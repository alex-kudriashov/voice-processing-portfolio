"""Compare PCM bypass, RNNoise, WebRTC NS, DeepFilterNet3 and SpeexDSP over SIP."""

import argparse
import hashlib
import json
import re
import shutil
import socket
import subprocess
import threading
import wave
from pathlib import Path

import numpy as np

from verify_call import CODEC, capture, codec_profile, run_call, verify_speech_relay, write_pcap

ROOT = Path('/work')
RESULTS = ROOT / 'build' / ('evs' if CODEC == 'evs' else f'compare-{CODEC}')
RATE = 8000
MODES = ('bypass', 'rnnoise', 'webrtc-ns', 'deepfilter', 'speexdsp')
# В эталоне есть тишина до и после фразы. После добавления шума
# начальный участок позволяет измерить фон без вклада речи.
PREFIX = int(1.6 * RATE)
SUFFIX = RATE


def read_wav(path, rate=RATE):
    # WAV хранит int16, а метрики считаем в долях полной шкалы PCM.
    with wave.open(str(path), 'rb') as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (1, 2, rate)
        return np.frombuffer(wav.readframes(wav.getnframes()), dtype='<i2').astype(float) / 32768


def write_wav(path, samples):
    with wave.open(str(path), 'wb') as wav:
        wav.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
        wav.writeframes(np.rint(np.clip(samples * 32768, -32768, 32767)).astype('<i2').tobytes())


def make_fixture(results, speech=None):
    if speech is None:
        source = results / 'speech-original.wav'
        speech = results / 'speech-8k.wav'
        subprocess.run(['espeak-ng', '-v', 'en-us', '-s', '155', '-w', str(source),
                        'This is a test of the telephone noise filter. '
                        'Please listen for the quiet sounds at the ends of words. '
                        'The same recording goes through both calls.'], check=True)
        subprocess.run(['sox', str(source), '-r', str(RATE), '-c', '1', '-b', '16', str(speech)], check=True)
    voice = read_wav(speech)
    peak = np.max(np.abs(voice), initial=0)
    if peak == 0:
        raise ValueError(f'Speech WAV is empty or silent: {speech}')
    voice *= 0.62 / peak
    clean = np.pad(voice, (PREFIX, SUFFIX))

    rng = np.random.default_rng(42)
    # Фиксированный seed даёт воспроизводимый шум. Смесь включает белый
    # шум, его сглаженную версию и гул. Уровень задаём относительно речи.
    white = rng.normal(size=len(clean))
    colored = np.convolve(white, np.ones(7) / 7, mode='same')
    t = np.arange(len(clean)) / RATE
    noise = 0.7 * colored + 0.18 * white + 0.14 * np.sin(2 * np.pi * 280 * t)
    noise *= np.sqrt(np.mean(voice ** 2) / np.mean(noise[PREFIX:-SUFFIX] ** 2)) / 10 ** (5 / 20)
    write_wav(results / 'reference.wav', clean)
    write_wav(results / 'input-noisy.wav', clean + noise)
    return clean


def verify_path(packets):
    # Сервис образует два независимых SIP-диалога. INVITE и ответы должны
    # быть видны по обе стороны Kamailio в каждом из них.
    messages = [(src, dst, data[offset:]) for _, src, dst, offset, data in packets]
    for src, dst in ((5061, 5070), (5070, 5062), (5062, 5070), (5070, 5060)):
        assert any((s, d) == (src, dst) and msg.startswith(b'INVITE ')
                   for s, d, msg in messages), f'Missing SIP INVITE {src}->{dst}'
    for src, dst in ((5062, 5070), (5070, 5061), (5060, 5070), (5070, 5062)):
        assert any((s, d) == (src, dst) and msg.startswith(b'SIP/2.0 200 ')
                   and re.search(rb'^CSeq: \d+ INVITE\r?$', msg, re.M)
                   for s, d, msg in messages), f'Missing SIP answer {src}->{dst}'
    assert not any((s, d) == (4100, 4000) for s, d, _ in messages), 'Direct media detected'

    return {'caller_to_service': verify_speech_relay(messages, 5061, 5062),
            'service_to_receiver': verify_speech_relay(messages, 5062, 5060)}


def run_mode(mode, results):
    # Для каждого режима сохраняем отдельный WAV, трассу и журналы.
    folder = results / mode
    folder.mkdir(exist_ok=True)
    packets = []
    stop = threading.Event()
    with socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3)) as sock:
        sock.bind(('lo', 3))
        sock.settimeout(0.2)
        listener = threading.Thread(target=capture, args=(sock, stop, packets))
        listener.start()
        try:
            codes = run_call(folder, results / 'input-noisy.wav', folder / 'received.wav', mode)
        finally:
            stop.set()
            listener.join()
            write_pcap(packets, folder / 'sip-rtp.pcap')
    assert codes == (0, 0), f'Client exit codes: {codes}'
    report = verify_path(packets)
    counters = re.search(
        r'speech_frames=(\d+) rnnoise_blocks=(\d+) webrtc_ns_blocks=(\d+) deepfilter_blocks=(\d+) '
        r'speexdsp_blocks=(\d+) filter_errors=(\d+) timed_frames=(\d+) processing_mean_us=([\d.eE+-]+) '
        r'processing_p95_us=([\d.eE+-]+) processing_max_us=([\d.eE+-]+)',
        (folder / 'rnnoise_service.log').read_text(),
    )
    assert counters, 'Missing media service counters'
    frames, rnnoise_blocks, webrtc_blocks, deepfilter_blocks, speex_blocks, errors, timed = map(int, counters.groups()[:7])
    mean, p95, maximum = map(float, counters.groups()[7:])
    assert frames > 0 and errors == 0 and 0 < timed <= frames
    assert rnnoise_blocks == (2 * frames if mode == 'rnnoise' else 0)
    assert webrtc_blocks == (2 * frames if mode == 'webrtc-ns' else 0)
    assert deepfilter_blocks == (2 * frames if mode == 'deepfilter' else 0)
    assert speex_blocks == (2 * frames if mode == 'speexdsp' else 0)
    assert 0 <= mean <= maximum and 0 <= p95 <= maximum
    return report | {
        'speech_frames': frames,
        'rnnoise_blocks': rnnoise_blocks,
        'webrtc_ns_blocks': webrtc_blocks,
        'deepfilter_blocks': deepfilter_blocks,
        'speexdsp_blocks': speex_blocks,
        'processing_us_per_20ms_frame': {
            'sample_count': timed, 'mean': mean, 'p95': p95, 'max': maximum,
        },
    }


def compare(clean, recorded):
    # Сначала ищем сдвиг записи грубо, в восемь раз прореживая отсчёты.
    # Затем уточняем позицию на полной частоте сравнения. Так задержка
    # кодека и буферов не будет считаться искажением формы сигнала.
    ref = clean[PREFIX:-SUFFIX]
    step = 8
    scores = np.correlate(recorded[::step], ref[::step], mode='valid')
    coarse = int(np.argmax(scores)) * step
    starts = range(max(0, coarse - step), min(len(recorded) - len(ref), coarse + step) + 1)
    start = max(starts, key=lambda offset: np.dot(ref, recorded[offset:offset + len(ref)]))
    got = recorded[start:start + len(ref)]
    # Проецируем принятый сигнал на чистый эталон. SI-SDR сравнивает
    # энергию этой проекции с энергией остатка после её вычитания.
    gain = np.dot(got, ref) / np.dot(ref, ref)
    projected = gain * ref
    si_sdr = 10 * np.log10(np.sum(projected ** 2) / np.sum((got - projected) ** 2))
    assert gain > 0.2, f'Speech missing or badly attenuated: gain={gain}'
    noise_window = recorded[start - RATE:start - RATE // 4]
    # RMS считаем на участке с фоном до речи. Нижняя граница нужна,
    # чтобы логарифм оставался конечным даже при точной тишине.
    assert len(noise_window) == 3 * RATE // 4, 'Incomplete pre-speech noise window'
    noise_dbfs = 20 * np.log10(max(np.sqrt(np.mean(noise_window ** 2)), 1e-10))
    return {
        'comparison_sample_rate_hz': RATE,
        'noise_only_rms_dbfs': round(float(noise_dbfs), 2),
        'speech_si_sdr_db': round(float(si_sdr), 2),
        'speech_gain_db': round(float(20 * np.log10(gain)), 2),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    input_options = parser.add_mutually_exclusive_group()
    input_options.add_argument('--speech-wav', type=Path, help='Recorded speech in mono 8 kHz PCM16 WAV')
    input_options.add_argument('--fixture-dir', type=Path, help='Directory with reference.wav and input-noisy.wav')
    parser.add_argument('--output-dir', type=Path, help='Directory for call recordings and reports')
    args = parser.parse_args()
    _, recording_rate, codec_label = codec_profile()
    results = args.output_dir or (RESULTS if args.speech_wav is None else ROOT / 'build' / f'recorded-{CODEC}')
    results.mkdir(parents=True, exist_ok=True)
    fixture_names = ('input-noisy.wav', 'reference.wav')
    if args.fixture_dir is not None:
        for name in fixture_names:
            if not (args.fixture_dir / name).is_file():
                parser.error(f'Missing {name} in {args.fixture_dir}')
        # Переиспользуем исходный WAV и эталон побайтно.
        # SHA-256 входа в отчёте позволяет подтвердить это независимо.
        for name in fixture_names:
            shutil.copyfile(args.fixture_dir / name, results / name)
        clean = read_wav(results / 'reference.wav')
    else:
        clean = make_fixture(results, args.speech_wav)

    input_sha = hashlib.sha256((results / 'input-noisy.wav').read_bytes()).hexdigest()
    report = {'codec': codec_label, 'reused_fixture': args.fixture_dir is not None,
              'input_sha256': input_sha}
    if args.speech_wav is not None:
        report['speech_source'] = args.speech_wav.name
    for mode in MODES:
        path = results / mode / 'received.wav'
        leg_report = run_mode(mode, results)
        recorded = read_wav(path, recording_rate)
        # Метрики считаем на частоте эталона, сохраняя исходную запись.
        matched = recorded
        if recording_rate != RATE:
            matched_rate = path.with_name('comparison-8k.wav')
            subprocess.run(['sox', str(path), str(matched_rate), 'rate', '-v', str(RATE)], check=True)
            matched = read_wav(matched_rate)
        report[mode] = leg_report | compare(clean, matched) | {
            'recording_sample_rate_hz': recording_rate,
            'duration_seconds': round(len(recorded) / recording_rate, 3),
        }
    report['noise_reduction_db'] = round(
        report['bypass']['noise_only_rms_dbfs'] - report['rnnoise']['noise_only_rms_dbfs'], 2)
    report['speech_si_sdr_change_db'] = round(
        report['rnnoise']['speech_si_sdr_db'] - report['bypass']['speech_si_sdr_db'], 2)
    report['sip_via_kamailio_rtp_via_rtpengine'] = True
    result = json.dumps(report, indent=2)
    (results / 'comparison.json').write_text(result + '\n')
    print(result)
    assert report['noise_reduction_db'] >= 3, 'Expected lower background noise on this fixture'
    if CODEC == 'evs' and args.speech_wav is None and args.output_dir is None:
        # Сохраняем привычные имена WAV для прогона EVS по умолчанию.
        shutil.copyfile(results / 'bypass' / 'received.wav', ROOT / 'received-bypass.wav')
        shutil.copyfile(results / 'rnnoise' / 'received.wav', ROOT / 'received.wav')


if __name__ == '__main__':
    main()
