import json
import math
import os
import re
import socket
import struct
import subprocess
import threading
import time
import wave
from array import array
from pathlib import Path


ROOT = Path('/work')
CODEC = os.environ.get('VOIP_LAB_CODEC', 'evs')
BUILD = ROOT / 'build' / f'relay-{CODEC}'
CONFIG = Path('/opt/voip-lab')
CLIENT = '/usr/local/bin/wav_call'
INPUT = BUILD / 'input.wav'
OUTPUT = BUILD / 'received.wav'
RELAY_PORTS = range(30000, 30100)
FREQUENCIES = (400, 625, 850, 1075)
RATE = 8000
EVS_COMPACT_BYTES = 33
CODEC_PROFILES = {
    'evs': ('EVS', 16000, 'EVS Primary 13.2 kbit/s'),
    'amr-wb': ('AMR-WB', 16000, 'AMR-WB'),
    'g711': ('PCMU', 8000, 'G.711 PCMU'),
}


def codec_profile():
    if CODEC not in CODEC_PROFILES:
        raise ValueError('VOIP_LAB_CODEC must be g711, amr-wb or evs')
    return CODEC_PROFILES[CODEC]


def write_fixture():
    # Четыре тона в заданном порядке проверяют содержимое принятого WAV.
    # Одной проверки существования файла было бы недостаточно.
    samples = array('h', [0] * (RATE // 4))
    for hz in FREQUENCIES:
        samples.extend(round(11000 * math.sin(2 * math.pi * hz * i / RATE))
                       for i in range(3 * RATE // 4))
    samples.extend([0] * (RATE // 4))
    with wave.open(str(INPUT), 'wb') as wav:
        wav.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
        wav.writeframes(samples.tobytes())


def wait_for_port(process, port, name):
    # Ждём фактической привязки UDP-сокета вместо фиксированной паузы.
    # Если служба падает при старте, сразу видим её код завершения.
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f'{name} exited: {process.returncode}')
        with open('/proc/net/udp') as sockets:
            if any(line.split()[1].endswith(f':{port:04X}') for line in list(sockets)[1:]):
                return
        time.sleep(0.02)
    raise TimeoutError(f'{name} did not bind UDP port {port}')


def capture(sock, stop, packets):
    # AF_PACKET читает кадры loopback. У одного локального пакета могут
    # быть две копии, поэтому исходящую отбрасываем и сохраняем входящую.
    while not stop.is_set():
        try:
            packet, address = sock.recvfrom(65535)
        except TimeoutError:
            continue
        if address[2] == socket.PACKET_OUTGOING or len(packet) < 42:
            continue
        if packet[12:14] != b'\x08\x00' or packet[23] != 17:
            continue
        # Ethernet-заголовок занимает 14 байт, IPv4 IHL задан в словах
        # по 4 байта, UDP-заголовок добавляет ещё 8 байт до SIP или RTP.
        offset = 14 + (packet[14] & 15) * 4
        src, dst = struct.unpack_from('!HH', packet, offset)
        if {src, dst} & {2223, 5060, 5061, 5062, 5070, 4000, 4001, 4100, 4101} or any(
                4200 <= port < 4300 for port in (src, dst)):
            packets.append((time.time_ns(), src, dst, offset + 8, packet))


def write_pcap(packets, output=BUILD / 'sip-rtp.pcap'):
    # Стандартный pcap с типом канала Ethernet. Его можно открыть в Wireshark
    # и сопоставить SDP с теми же пакетами, которые проверил скрипт.
    with open(output, 'wb') as trace:
        trace.write(struct.pack('<IHHIIII', 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1))
        for timestamp, _, _, _, packet in packets:
            sec, ns = divmod(timestamp, 1_000_000_000)
            trace.write(struct.pack('<IIII', sec, ns // 1000, len(packet), len(packet)))
            trace.write(packet)


def speech_sdp(messages, src, dst, prefix):
    # Ищем SDP только в нужном направлении SIP и только для INVITE.
    # Иначе 200 OK на BYE можно ошибочно принять за ответ на звонок.
    for sender, receiver, msg in messages:
        if (sender, receiver) != (src, dst) or not msg.startswith(prefix):
            continue
        headers, separator, body = msg.partition(b'\r\n\r\n')
        if not separator or not re.search(rb'^CSeq: \d+ INVITE\r?$', headers, re.M):
            continue
        for section in re.split(rb'(?m)^m=', body)[1:]:
            media = section.splitlines()[0].split()
            if not media or media[0] != b'audio':
                continue
            encoding, clock, _ = codec_profile()
            mapping = f'{encoding}/{clock}'.encode()
            rtpmap = re.search(rb'^a=rtpmap:(\d+) ' + mapping + rb'(?:/1)?\r?$', section, re.M | re.I)
            if CODEC == 'g711':
                # Для PCMU статический PT 0 допустим без строки a=rtpmap.
                explicit = re.search(rb'^a=rtpmap:0 ', section, re.M)
                assert (not explicit or (rtpmap and rtpmap[1] == b'0'))
                payload = 0
            else:
                assert rtpmap, f'No {encoding} in audio SDP {src}->{dst}'
                payload = int(rtpmap[1])
                assert 96 <= payload <= 127
            pt = str(payload).encode()
            assert pt in media[3:], f'Missing {encoding} PT {payload} in m=audio'
            dtmf = re.findall(rb'^a=rtpmap:(\d+) telephone-event/', section, re.M | re.I)
            assert set(media[3:]) <= {pt, *dtmf}, 'Unexpected audio format in SDP'
            fmtp = re.search(rb'^a=fmtp:' + pt + rb' ([^\r\n]*)', section, re.M)
            params = set(part.strip() for part in fmtp[1].split(b';')) if fmtp else set()
            if CODEC == 'evs':
                assert {b'br=13.2', b'bw=wb', b'dtx=0'} <= params, f'Unexpected EVS fmtp: {params}'
            return {'port': int(media[1]), 'payload_type': payload,
                    'rtpmap': rtpmap[0].strip().decode() if rtpmap else 'a=rtpmap:0 PCMU/8000',
                    'fmtp': fmtp[0].decode() if fmtp else None}
    raise AssertionError(f'No SDP {prefix!r} on SIP {src}->{dst}')


def verify_speech_packet(packet, expected):
    # Проверяем версию RTP и тип нагрузки. При подсчёте полезных байтов
    # исключаем основной заголовок, список CSRC, расширение и padding.
    assert len(packet) >= 14 and packet[0] >> 6 == 2
    assert packet[1] & 127 == expected['payload_type'], 'RTP payload type differs from SDP'
    pos = 12 + 4 * (packet[0] & 15)
    if packet[0] & 0x10:
        pos += 4 + 4 * struct.unpack_from('!H', packet, pos + 2)[0]
    end = len(packet) - (packet[-1] if packet[0] & 0x20 else 0)
    size = end - pos
    assert size > 0, 'Empty speech payload'
    if CODEC == 'evs':
        assert size == EVS_COMPACT_BYTES, 'Expected a single 264-bit EVS Primary compact frame'
    return size


def verify_speech_relay(messages, left_sip, right_sip):
    # Четыре SDP показывают адреса до и после переписывания Kamailio.
    # Из них получаем оба порта оконечных клиентов и оба порта rtpengine.
    left = [speech_sdp(messages, left_sip, 5070, b'INVITE '),
            speech_sdp(messages, 5070, left_sip, b'SIP/2.0 200 ')]
    right = [speech_sdp(messages, 5070, right_sip, b'INVITE '),
             speech_sdp(messages, right_sip, 5070, b'SIP/2.0 200 ')]
    _, clock, _ = codec_profile()
    step = clock // 50
    sizes = set()
    left_port, relay_left, relay_right, right_port = [item['port'] for item in left + right]
    assert relay_left in RELAY_PORTS and relay_right in RELAY_PORTS

    def flow(src, dst, expected):
        packets = list(dict.fromkeys(packet for s, d, packet in messages if (s, d) == (src, dst)))
        assert len(packets) >= 100, 'Incomplete RTP speech stream'
        for packet in packets:
            sizes.add(verify_speech_packet(packet, expected))
        seq_times = [struct.unpack_from('!HI', packet, 2) for packet in packets]
        # Смотрим шаг только у соседних sequence numbers. Маски учитывают
        # переполнение счётчиков на 16 и 32 бит. 16 000 × 0,02 = 320 тиков.
        steps = [(b[1] - a[1]) & 0xffffffff for a, b in zip(seq_times, seq_times[1:])
                 if (b[0] - a[0]) & 0xffff == 1]
        assert len(steps) >= 95 and all(value == step for value in steps), 'Unexpected RTP timestamp step'
        return packets

    inbound = flow(left_port, relay_left, left[1])
    outbound = flow(relay_right, right_port, right[1])
    reverse_in = flow(right_port, relay_right, right[0])
    reverse_out = flow(relay_left, left_port, left[0])
    # Сравниваем сами RTP-пакеты на входе и выходе в обоих направлениях.
    # Совпадение подтверждает пересылку, а проверка портов исключает обход.
    forward_matches = len(set(inbound) & set(outbound))
    reverse_matches = len(set(reverse_in) & set(reverse_out))
    assert min(forward_matches, reverse_matches) >= 100, 'RTP bypassed the relay'
    assert not any({s, d} == {left_port, right_port} for s, d, _ in messages), 'Direct RTP detected'
    return {'sdp_offer': left[0]['rtpmap'], 'sdp_answer': right[1]['rtpmap'],
            'sdp_rewritten_offer': right[0]['rtpmap'], 'sdp_rewritten_answer': left[1]['rtpmap'],
            'sdp_answer_fmtp': right[1]['fmtp'], 'codec_clock_hz': clock,
            'rtp_timestamp_step': step, 'rtp_payload_bytes': min(sizes) if len(sizes) == 1 else sorted(sizes),
            'forward_route': [left_port, relay_left, relay_right, right_port],
            'matches_forward': forward_matches, 'matches_reverse': reverse_matches}


def detect_tones(samples, rate):
    # В каждом окне меряем вклад известных частот через синус и косинус.
    # Оставляем доминирующий тон и схлопываем соседние одинаковые окна.
    length = rate // 10
    phases = [(hz, [(math.cos(2 * math.pi * hz * n / rate),
                     math.sin(2 * math.pi * hz * n / rate)) for n in range(length)])
              for hz in FREQUENCIES]
    found = []
    for pos in range(0, len(samples) - length + 1, length):
        chunk = samples[pos:pos + length]
        if sum(sample * sample for sample in chunk) / length < 500 ** 2:
            continue
        scores = []
        for hz, basis in phases:
            real = sum(sample * cos for sample, (cos, _) in zip(chunk, basis))
            imag = sum(sample * sin for sample, (_, sin) in zip(chunk, basis))
            scores.append((real * real + imag * imag, hz))
        score, hz = max(scores)
        if score > 4 * (sum(value for value, _ in scores) - score):
            if not found or found[-1] != hz:
                found.append(hz)
    return found


def run_call(build=BUILD, input_wav=INPUT, output_wav=OUTPUT, service_mode=None):
    with wave.open(str(input_wav), 'rb') as wav:
        # Отправитель воспроизводит WAV в реальном времени. Оставляем
        # запас на установление SIP-вызова и завершение после конца файла.
        sender_timeout = max(20, wav.getnframes() / wav.getframerate() + 10)
    # Проверяем конфигурацию и запускаем службы в порядке их зависимостей.
    # Прямой режим идёт на lab, сравнительный — через сервис на clean-200.
    subprocess.run(['kamailio', '-c', '-f', str(CONFIG / 'kamailio.cfg')], check=True)
    processes = []
    from contextlib import ExitStack
    with ExitStack() as stack:
        def start(name, command, port):
            log = stack.enter_context(open(build / f'{name}.log', 'wb'))
            process = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT)
            processes.append(process)
            wait_for_port(process, port, name)
            return process

        try:
            start('rtpengine', ['rtpengine', '--config-file', str(CONFIG / 'rtpengine.conf')], 2223)
            start('kamailio', ['kamailio', '-DD', '-E', '-f', str(CONFIG / 'kamailio.cfg')], 5070)
            receiver = start('receiver', [CLIENT, 'recv', str(output_wav)], 5060)
            destination = 'lab'
            service = None
            if service_mode:
                service = start('rnnoise_service', ['/usr/local/bin/rnnoise_service', service_mode], 5062)
                destination = 'clean-200'
            with open(build / 'sender.log', 'wb') as sender_log:
                sender = subprocess.run([CLIENT, 'send', str(input_wav), f'sip:{destination}@127.0.0.1:5070'],
                                        stdout=sender_log, stderr=subprocess.STDOUT,
                                        timeout=sender_timeout, check=False)
            receiver.wait(timeout=10)
            if service and service.wait(timeout=10) != 0:
                raise RuntimeError(f'RNNoise service exited: {service.returncode}')
            return sender.returncode, receiver.returncode
        finally:
            # Останавливаем в обратном порядке, даже если проверка упала.
            for process in reversed(processes):
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()


def main():
    codec_profile()
    BUILD.mkdir(parents=True, exist_ok=True)
    write_fixture()
    packets = []
    stop = threading.Event()
    with socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3)) as sock:
        sock.bind(('lo', 3))
        sock.settimeout(0.2)
        listener = threading.Thread(target=capture, args=(sock, stop, packets))
        listener.start()
        try:
            sender_exit, receiver_exit = run_call()
        finally:
            stop.set()
            listener.join()
            write_pcap(packets)

    assert sender_exit == receiver_exit == 0, f'Client exit codes: {sender_exit}, {receiver_exit}'
    messages = [(src, dst, packet[offset:]) for _, src, dst, offset, packet in packets]

    def sip_seen(src, dst, first_line, cseq_method):
        return any((s, d) == (src, dst) and msg.startswith(first_line)
                   and any(line.startswith(b'CSeq:') and line.endswith(b' ' + cseq_method)
                           for line in msg.splitlines()) for s, d, msg in messages)

    for src, dst in ((5061, 5070), (5070, 5060)):
        for method in (b'INVITE', b'ACK', b'BYE'):
            assert sip_seen(src, dst, method + b' ', method), f'No {method!r} on SIP {src}->{dst}'
        assert sip_seen(dst, src, b'SIP/2.0 200 ', b'INVITE'), f'No SIP answer on {dst}->{src}'
    assert not any({s, d} == {5060, 5061} for s, d, _ in messages), 'Direct SIP detected'
    for command in (b'5:offer', b'6:answer', b'6:delete'):
        # Это bencode-строки из NG-трафика: длина имени, двоеточие и имя.
        assert any(d == 2223 and command in msg for _, d, msg in messages), f'No NG {command!r}'

    speech = verify_speech_relay(messages, 5061, 5060)

    with wave.open(str(OUTPUT), 'rb') as wav:
        assert wav.getnchannels() == 1 and wav.getsampwidth() == 2, 'Unexpected WAV format'
        rate = wav.getframerate()
        duration = wav.getnframes() / rate
        samples = array('h', wav.readframes(wav.getnframes()))
    tones = detect_tones(samples, rate)
    assert tones == list(FREQUENCIES), f'Unexpected tone sequence: {tones}'
    report = {
        'sender_exit': sender_exit,
        'receiver_exit': receiver_exit,
        'sip_invite_200_ack_bye_via_udp_5070': True,
        'rtpengine_ng_offer_answer_delete': True,
        'direct_sip_or_forward_rtp_detected': False,
        CODEC.replace('-', '_'): speech,
        'wav_sample_rate_hz': rate,
        'wav_duration_seconds': round(duration, 3),
        'wav_verified_tones_hz': tones,
    }
    result = json.dumps(report, indent=2)
    (BUILD / 'verification.json').write_text(result + '\n')
    print(result)


if __name__ == '__main__':
    main()
