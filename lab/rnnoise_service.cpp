// Медиасервис работает как B2BUA: завершает входящий SIP-диалог на себе
// и открывает отдельный исходящий диалог. Kamailio направляет сигнализацию,
// rtpengine пересылает RTP, а здесь обрабатывается уже декодированный PCM.
#include <pjsua2.hpp>
#include <rnnoise.h>

#include "codec.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

// Частота внутреннего аудиомоста — 48 кГц для RNNoise. Преобразование
// между частотой кодека и частотой моста выполняет PJMEDIA.
constexpr unsigned pcmRate = 48000;
constexpr unsigned blockSamples = 480;
constexpr unsigned frameSamples = 2 * blockSamples;
constexpr unsigned frameBytes = frameSamples * sizeof(std::int16_t);

class SpeechPort final : public pj::AudioMediaPort {
public:
    explicit SpeechPort(bool filter) : filter_(filter) {
        // Модель и её состояние создаём один раз для обрабатываемого
        // направления звонка. В режиме bypass тот же порт работает без модели.
        if (filter_) {
            state_.reset(rnnoise_create(nullptr));
            if (!state_ || rnnoise_get_frame_size() != blockSamples)
                throw std::runtime_error("Cannot initialize the RNNoise 10 ms filter");
        }

        pj::MediaFormatAudio format;
        format.init(PJMEDIA_FORMAT_PCM, pcmRate, 1, 20000, 16);
        createPort("speech-processor", format);
    }

    void onFrameReceived(pj::MediaFrame& frame) override {
        // Вызывается аудиомостом, когда готов входной 20-мс кадр PCM.
        // Проверяем его формат, прежде чем читать 960 16-битных отсчётов.
        if (frame.type != PJMEDIA_FRAME_TYPE_AUDIO || frame.buf.size() != frameBytes)
            return;

        std::memcpy(samples_.data(), frame.buf.data(), frameBytes);
        if (filter_) {
            // RNNoise принимает 10 мс за вызов, поэтому кадр моста делим
            // пополам. Амплитуды переводим из int16 в float без деления
            // на 32768: RNNoise ожидает шкалу 16-битного PCM.
            for (unsigned offset = 0; offset < frameSamples; offset += blockSamples) {
                std::array<float, blockSamples> block;
                for (unsigned i = 0; i < blockSamples; ++i)
                    block[i] = static_cast<float>(samples_[offset + i]);
                rnnoise_process_frame(state_.get(), block.data(), block.data());
                // Насыщение перед обратным преобразованием защищает от
                // выхода результата фильтра за диапазон int16.
                for (unsigned i = 0; i < blockSamples; ++i) {
                    const float sample = std::clamp(block[i], -32768.0f, 32767.0f);
                    samples_[offset + i] = static_cast<std::int16_t>(std::lrint(sample));
                }
                filteredBlocks.fetch_add(1, std::memory_order_relaxed);
            }
        }
        receivedFrames.fetch_add(1, std::memory_order_relaxed);
        ready_ = true;
    }

    void onFrameRequested(pj::MediaFrame& frame) override {
        // Запрос кадра для исходящего участка инициирует аудиомост.
        // Пока входных данных нет, отдаём тишину того же размера.
        if (frame.size < frameBytes)
            return;
        frame.type = PJMEDIA_FRAME_TYPE_AUDIO;
        frame.buf.resize(frameBytes);
        frame.size = frameBytes;
        if (ready_) {
            std::memcpy(frame.buf.data(), samples_.data(), frameBytes);
            ready_ = false;
        } else {
            std::fill(frame.buf.begin(), frame.buf.end(), 0);
        }
    }

    // Счётчики читает сигнальный поток. Тест проверяет, что на входной
    // кадр действительно приходится два вызова RNNoise или ни одного.
    std::atomic<unsigned> receivedFrames{0};
    std::atomic<unsigned> filteredBlocks{0};

private:
    bool filter_;
    std::unique_ptr<DenoiseState, decltype(&rnnoise_destroy)> state_{nullptr, rnnoise_destroy};
    std::array<std::int16_t, frameSamples> samples_{};
    // Оба аудиоколбэка работают в одном потоке тактирования моста.
    // Буфер хранит один кадр. Прямой вызов RNNoise подходит для этого
    // однозвонкового теста; масштабирование потребует замеров задержки.
    bool ready_ = false;
};

// Один SIP-диалог. Состояние вызова хранится отдельно от статуса медиапорта.
class CallLeg final : public pj::Call {
public:
    CallLeg(pj::Account& account, int id = PJSUA_INVALID_ID) : pj::Call(account, id) {}

    void onCallState(pj::OnCallStateParam&) override {
        const auto info = getInfo();
        state = info.state;
        lastStatus = info.lastStatusCode;
    }

    std::unique_ptr<pj::AudioMedia> activeAudio() {
        // Канал можно соединять с портом только после активации медиа.
        for (const auto& media : getInfo().media) {
            if (media.type == PJMEDIA_TYPE_AUDIO && media.status == PJSUA_CALL_MEDIA_ACTIVE)
                return std::make_unique<pj::AudioMedia>(getAudioMedia(media.index));
        }
        return nullptr;
    }

    pjsip_inv_state state = PJSIP_INV_STATE_NULL;
    pjsip_status_code lastStatus = PJSIP_SC_NULL;
};

class ServiceAccount final : public pj::Account {
public:
    void onIncomingCall(pj::OnIncomingCallParam& incoming) override {
        // Учебный процесс обслуживает один звонок. 486 Busy Here
        // не даёт второму вызову заменить рабочий контекст.
        if (inbound) {
            pj::Call busy(*this, incoming.callId);
            pj::CallOpParam reject;
            reject.statusCode = PJSIP_SC_BUSY_HERE;
            busy.answer(reject);
            return;
        }

        inbound = std::make_unique<CallLeg>(*this, incoming.callId);
        // 180 Ringing сообщает, что вызов принят к обработке. Ответ 200 OK
        // отправим после того, как подтвердится исходящий диалог.
        pj::CallOpParam ringing;
        ringing.statusCode = PJSIP_SC_RINGING;
        inbound->answer(ringing);
    }

    std::unique_ptr<CallLeg> inbound;
};

void hangupIfActive(CallLeg& leg) {
    // Завершение одного SIP-диалога не завершает второй автоматически.
    if (leg.state != PJSIP_INV_STATE_DISCONNECTED) {
        pj::CallOpParam bye;
        leg.hangup(bye);
    }
}

int run(bool filter) {
    const auto codec = voipLab::selectedSpeechCodec();
    pj::Endpoint endpoint;
    endpoint.libCreate();
    pj::EpConfig config;
    config.uaConfig.maxCalls = 4;
    // Состояния обоих вызовов обновляются в главном цикле. Звуковые
    // кадры приходят из потока тактирования аудиомоста.
    config.uaConfig.threadCnt = 0;
    config.uaConfig.mainThreadOnly = true;
    config.medConfig.clockRate = pcmRate;
    config.medConfig.noVad = true;
    endpoint.libInit(config);

    pj::TransportConfig sip;
    sip.port = 5062;
    // C++-сервис слушает SIP отдельно от прокси, а RTP принимает
    // на автоматически выделяемых портах из своего медиадиапазона.
    sip.boundAddress = "127.0.0.1";
    endpoint.transportCreate(PJSIP_TRANSPORT_UDP, sip);
    endpoint.libStart();
    voipLab::enableSpeechCodec(endpoint, codec);
    endpoint.audDevManager().setNullDev();

    ServiceAccount account;
    pj::AccountConfig settings;
    settings.idUri = "sip:processor@127.0.0.1:5062";
    settings.mediaConfig.transportConfig.boundAddress = "127.0.0.1";
    settings.mediaConfig.transportConfig.port = 4200;
    settings.mediaConfig.transportConfig.portRange = 98;
    account.create(settings);

    SpeechPort speech(filter);
    std::unique_ptr<CallLeg> outbound;
    bool answered = false;
    bool connected = false;

    for (;;) {
        endpoint.libHandleEvents(20);
        if (!account.inbound)
            continue;

        auto& inbound = *account.inbound;
        if (inbound.state == PJSIP_INV_STATE_DISCONNECTED) {
            // Отмена или завершение со стороны звонящего закрывает второй участок.
            if (outbound)
                hangupIfActive(*outbound);
            break;
        }

        if (!outbound) {
            // Новый INVITE снова проходит через Kamailio, но на адрес lab.
            // Адрес clean-200 привёл бы обратно в этот же обработчик.
            outbound = std::make_unique<CallLeg>(account);
            pj::CallOpParam request(true);
            request.opt.audioCount = 1;
            request.opt.videoCount = 0;
            request.opt.textCount = 0;
            outbound->makeCall("sip:lab@127.0.0.1:5070", request);
        }

        if (outbound->state == PJSIP_INV_STATE_DISCONNECTED) {
            // Если второй участок не удалось установить, возвращаем отказ.
            // Для уже принятого входящего звонка инициируем завершение.
            if (answered) {
                hangupIfActive(inbound);
            } else {
                pj::CallOpParam reject;
                reject.statusCode = outbound->lastStatus >= 300
                    ? outbound->lastStatus : PJSIP_SC_SERVICE_UNAVAILABLE;
                inbound.answer(reject);
            }
            break;
        }

        if (!answered && outbound->state == PJSIP_INV_STATE_CONFIRMED) {
            pj::CallOpParam answer(true);
            answer.statusCode = PJSIP_SC_OK;
            answer.opt.audioCount = 1;
            answer.opt.videoCount = 0;
            answer.opt.textCount = 0;
            inbound.answer(answer);
            answered = true;
        }

        if (answered && !connected) {
            auto source = inbound.activeAudio();
            auto destination = outbound->activeAudio();
            if (source && destination) {
                // Прямое направление проходит через SpeechPort в PCM.
                // Обратное направление связываем через PCM напрямую.
                source->startTransmit(speech);
                speech.startTransmit(*destination);
                destination->startTransmit(*source);
                connected = true;
            }
        }
    }

    // Даём SIP-стеку обработать заключительный обмен BYE перед удалением порта.
    for (int i = 0; i < 10; ++i)
        endpoint.libHandleEvents(20);

    std::cout << "speech_frames=" << speech.receivedFrames.load()
              << " rnnoise_blocks=" << speech.filteredBlocks.load() << '\n';
    return connected && speech.receivedFrames.load() > 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc == 2 ? argv[1] : "";
    if (mode != "bypass" && mode != "rnnoise") {
        std::cerr << "Usage: rnnoise_service bypass|rnnoise\n";
        return 2;
    }
    try {
        return run(mode == "rnnoise");
    } catch (const pj::Error& error) {
        std::cerr << error.info() << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
}
