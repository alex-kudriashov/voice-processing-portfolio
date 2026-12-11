// Одна программа играет две роли. В режиме send WAV подаётся в звуковой
// канал звонка. В режиме recv программа отвечает и записывает принятый PCM.
// PJSUA2 ведёт SIP-диалог, а PJMEDIA кодирует звук и передаёт кадры в RTP.
#include <pjsua2.hpp>
#include <pjmedia/wav_port.h>

#include "lab/codec.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <string>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

class WavPlayer final : public pj::AudioMediaPlayer {
public:
    // Уведомление о конце файла может прийти из медиапотока. Атомарный флаг
    // передаёт событие в главный цикл, где и завершается SIP-диалог.
    std::atomic<bool> eof{false};

    void onEof2() override {
        eof.store(true);
    }
};

class LabCall final : public pj::Call {
public:
    LabCall(pj::Account& account, int id = PJSUA_INVALID_ID)
        : pj::Call(account, id) {}

    bool disconnected = false;

    void onCallState(pj::OnCallStateParam&) override {
        // Состояние SIP-диалога и состояние аудиоканала проверяются отдельно.
        // После DISCONNECTED главный цикл больше не обращается к медиапорту.
        const auto info = getInfo();
        std::cout << "SIP: " << info.stateText << '\n';
        disconnected = info.state == PJSIP_INV_STATE_DISCONNECTED;
    }
};

class LabAccount final : public pj::Account {
public:
    std::unique_ptr<LabCall> call;

    void onIncomingCall(pj::OnIncomingCallParam& incoming) override {
        // Объект вызова хранится в аккаунте на протяжении всего звонка.
        // 200 OK принимает предложенный SIP-вызов и несёт SDP-ответ.
        call = std::make_unique<LabCall>(*this, incoming.callId);
        pj::CallOpParam answer;
        answer.statusCode = PJSIP_SC_OK;
        call->answer(answer);
    }
};

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    const bool sending = mode == "send";
    if ((sending && argc != 3 && argc != 4) ||
        (!sending && (mode != "recv" || argc != 3))) {
        std::cerr << "Usage: wav_call send input.wav [sip:destination] | recv received.wav\n";
        return 2;
    }

    const unsigned sipPort = sending ? 5061 : 5060;

    try {
        const auto codec = voipLab::selectedSpeechCodec();
        pj::Endpoint endpoint;
        endpoint.libCreate();

        pj::EpConfig config;
        config.uaConfig.maxCalls = 1;
        // Сигнальные события обслуживаются главным циклом libHandleEvents.
        // Тактирование аудиомоста работает отдельно от этого цикла.
        config.uaConfig.threadCnt = 0;
        config.uaConfig.mainThreadOnly = true;
        config.medConfig.clockRate = codec.sampleRate;
        config.medConfig.noVad = true; // Передаём в RTP и паузы из WAV.
        endpoint.libInit(config);

        pj::TransportConfig sip;
        // SIP и RTP используют разные UDP-сокеты. Этот сокет нужен для SIP.
        sip.port = sipPort;
        sip.boundAddress = "127.0.0.1";
        endpoint.transportCreate(PJSIP_TRANSPORT_UDP, sip);
        endpoint.libStart();
        voipLab::enableSpeechCodec(endpoint, codec);
        endpoint.audDevManager().setNullDev(); // Тактирование без аудиокарты.

        LabAccount account;
        pj::AccountConfig accountConfig;
        accountConfig.idUri = "sip:lab@127.0.0.1:" + std::to_string(sipPort);
        auto& mediaTransport = accountConfig.mediaConfig.transportConfig;
        // Это начальные порты медиатранспорта, которые участвуют в SDP.
        // При звонке через Kamailio прокси подставляет порты rtpengine.
        mediaTransport.boundAddress = "127.0.0.1";
        mediaTransport.port = sending ? 4100 : 4000;
        account.create(accountConfig);

        WavPlayer player;
        pj::AudioMediaRecorder recorder;

        if (sending) {
            // PJMEDIA сам считывает PCM из файла и подгоняет частоту для
            // аудиомоста. Частота входного WAV не задаёт кодек в SDP.
            player.createPlayer(argv[2], PJMEDIA_FILE_NO_LOOP);
            account.call = std::make_unique<LabCall>(account);

            pj::CallOpParam request(true);
            request.opt.audioCount = 1;
            request.opt.videoCount = 0;
            // По умолчанию идём к приёмнику напрямую. Явный SIP-адрес
            // позволяет вместо этого направить вызов через Kamailio.
            const char* destination = argc == 4 ? argv[3] : "sip:lab@127.0.0.1:5060";
            account.call->makeCall(destination, request);
        } else {
            recorder.createRecorder(argv[2]);
            std::cout << "Waiting on SIP port " << sipPort << '\n';
        }

        bool connectedAudio = false;
        bool hangupSent = false;
        auto hangupAt = Clock::time_point::max();

        for (;;) {
            endpoint.libHandleEvents(20);

            if (!account.call)
                continue;
            if (account.call->disconnected)
                break;

            if (!connectedAudio) {
                // Одного успешного SIP-ответа мало: соединяем источник
                // или приёмник только с уже активным аудиопортом вызова.
                for (const auto& media : account.call->getInfo().media) {
                    if (media.type != PJMEDIA_TYPE_AUDIO ||
                        media.status != PJSUA_CALL_MEDIA_ACTIVE) {
                        continue;
                    }

                    auto audio = account.call->getAudioMedia(media.index);
                    // startTransmit связывает источник PCM с потребителем.
                    // На сетевой стороне PJMEDIA применяет согласованный кодек.
                    if (sending)
                        player.startTransmit(audio);   // WAV → звонок
                    else
                        audio.startTransmit(recorder); // Звонок → WAV

                    connectedAudio = true;
                    break;
                }
            }

            if (sending && player.eof.exchange(false) &&
                hangupAt == Clock::time_point::max()) {
                // Даём хвосту звука пройти через медиабуферы.
                hangupAt = Clock::now() + 500ms;
            }

            if (!hangupSent && Clock::now() >= hangupAt) {
                // Завершение идёт штатным SIP-сообщением BYE, поэтому
                // принимающая сторона успевает закрыть свой WAV.
                hangupSent = true;
                pj::CallOpParam bye;
                account.call->hangup(bye);
            }
        }

        // При выходе деструктор recorder закрывает и финализирует WAV.
        return connectedAudio && (!sending || hangupSent) ? 0 : 1;
    } catch (const pj::Error& error) {
        std::cerr << error.info() << '\n';
        return 1;
    }
}
