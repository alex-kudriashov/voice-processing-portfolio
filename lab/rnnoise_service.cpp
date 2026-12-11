// Медиасервис работает как B2BUA: завершает входящий SIP-диалог на себе
// и открывает отдельный исходящий диалог. Kamailio направляет сигнализацию,
// rtpengine пересылает RTP, а здесь обрабатывается уже декодированный PCM.
#include <pjsua2.hpp>
#include <rnnoise.h>
#include <speex/speex_preprocess.h>
#include <webrtc/modules/audio_processing/include/audio_processing.h>

#include "codec.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// C ABI модуля libDF из DeepFilterNet v0.5.6 (libDF/src/capi.rs).
extern "C" {
struct DFState;
DFState* df_create(const char* path, float attenuationLimitDb);
std::size_t df_get_frame_length(DFState* state);
float df_process_frame(DFState* state, float* input, float* output);
void df_free(DFState* state);
}

namespace {

// Частота внутреннего аудиомоста — 48 кГц. Преобразование
// между частотой кодека и частотой моста выполняет PJMEDIA.
constexpr unsigned pcmRate = 48000;
constexpr unsigned blockSamples = 480;
constexpr unsigned frameSamples = 2 * blockSamples;
constexpr unsigned frameBytes = frameSamples * sizeof(std::int16_t);
enum class Filter { bypass, rnnoise, webrtcNs, deepfilter, speexdsp };

struct FrameTiming {
    std::size_t count;
    double meanUs;
    double p95Us;
    double maxUs;
};

class SpeechPort final : public pj::AudioMediaPort {
public:
    explicit SpeechPort(Filter filter) : filter_(filter) {
        // Модель и её состояние создаём один раз для обрабатываемого
        // направления звонка. В режиме bypass тот же порт работает без модели.
        if (filter_ == Filter::rnnoise) {
            rnnoise_.reset(rnnoise_create(nullptr));
            if (!rnnoise_ || rnnoise_get_frame_size() != blockSamples)
                throw std::runtime_error("Cannot initialize the RNNoise 10 ms filter");
        }
        if (filter_ == Filter::webrtcNs) {
            webrtc_.reset(webrtc::AudioProcessing::Create());
            if (!webrtc_ ||
                webrtc_->noise_suppression()->set_level(webrtc::NoiseSuppression::kModerate) != 0 ||
                webrtc_->noise_suppression()->Enable(true) != 0)
                throw std::runtime_error("Cannot initialize WebRTC noise suppression");
        }
        if (filter_ == Filter::deepfilter) {
            deepfilter_.reset(df_create("/opt/voip-lab/DeepFilterNet3_onnx.tar.gz", 100.0f));
            if (!deepfilter_ || df_get_frame_length(deepfilter_.get()) != blockSamples)
                throw std::runtime_error("Cannot initialize the DeepFilterNet3 10 ms filter");
        }
        if (filter_ == Filter::speexdsp) {
            speex_.reset(speex_preprocess_state_init(blockSamples, pcmRate));
            int denoise = 1;
            int agc = 0;
            spx_int32_t attenuationDb = -15;
            if (!speex_ ||
                speex_preprocess_ctl(speex_.get(), SPEEX_PREPROCESS_SET_DENOISE, &denoise) != 0 ||
                speex_preprocess_ctl(speex_.get(), SPEEX_PREPROCESS_SET_AGC, &agc) != 0 ||
                speex_preprocess_ctl(speex_.get(), SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &attenuationDb) != 0)
                throw std::runtime_error("Cannot initialize SpeexDSP noise suppression");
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

        const auto started = std::chrono::steady_clock::now();
        std::memcpy(samples_.data(), frame.buf.data(), frameBytes);
        if (filter_ == Filter::speexdsp) {
            for (unsigned offset = 0; offset < frameSamples; offset += blockSamples) {
                // SpeexDSP меняет PCM на месте. Возвращаемый флаг VAD
                // не используется для управления аудиопотоком.
                speex_preprocess_run(speex_.get(), samples_.data() + offset);
                speexBlocks.fetch_add(1, std::memory_order_relaxed);
            }
        } else if (filter_ != Filter::bypass) {
            // Фильтры принимают блоки по 10 мс. RNNoise использует шкалу
            // int16, а WebRTC и DeepFilterNet — диапазон [-1, 1].
            const float scale = filter_ == Filter::rnnoise ? 1.0f : 32768.0f;
            for (unsigned offset = 0; offset < frameSamples; offset += blockSamples) {
                std::array<float, blockSamples> block;
                for (unsigned i = 0; i < blockSamples; ++i)
                    block[i] = static_cast<float>(samples_[offset + i]) / scale;
                if (filter_ == Filter::rnnoise) {
                    rnnoise_process_frame(rnnoise_.get(), block.data(), block.data());
                    rnnoiseBlocks.fetch_add(1, std::memory_order_relaxed);
                } else if (filter_ == Filter::webrtcNs) {
                    const float* input = block.data();
                    float* output = block.data();
                    if (webrtc_->ProcessStream(&input, webrtcFormat_, webrtcFormat_, &output) != 0) {
                        filterErrors.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                    webrtcBlocks.fetch_add(1, std::memory_order_relaxed);
                } else {
                    // У libDF входной и выходной массивы должны быть отдельными.
                    std::array<float, blockSamples> output;
                    df_process_frame(deepfilter_.get(), block.data(), output.data());
                    if (!std::all_of(output.begin(), output.end(), [](float sample) {
                            return std::isfinite(sample);
                        })) {
                        filterErrors.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                    block = output;
                    deepfilterBlocks.fetch_add(1, std::memory_order_relaxed);
                }
                // Насыщение перед обратным преобразованием защищает от
                // выхода результата фильтра за диапазон int16.
                for (unsigned i = 0; i < blockSamples; ++i) {
                    const float sample = std::clamp(block[i] * scale, -32768.0f, 32767.0f);
                    samples_[offset + i] = static_cast<std::int16_t>(std::lrint(sample));
                }
            }
        }
        ready_ = true;
        const auto elapsed = std::chrono::steady_clock::now() - started;
        const auto index = receivedFrames.load(std::memory_order_relaxed);
        if (index < timingNs_.size())
            timingNs_[index] = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
        receivedFrames.store(index + 1, std::memory_order_release);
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

    FrameTiming timing(unsigned frames) const {
        const auto count = std::min<std::size_t>(frames, timingNs_.size());
        if (!count)
            return {};
        std::vector<std::uint64_t> durations(timingNs_.begin(), timingNs_.begin() + count);
        double sum = 0;
        for (const auto ns : durations)
            sum += ns;
        std::sort(durations.begin(), durations.end());
        const auto p95 = (count * 95 + 99) / 100 - 1;
        return {count, sum / count / 1000, durations[p95] / 1000.0, durations.back() / 1000.0};
    }

    // Счётчики читает сигнальный поток после завершения вызова.
    std::atomic<unsigned> receivedFrames{0};
    std::atomic<unsigned> rnnoiseBlocks{0};
    std::atomic<unsigned> webrtcBlocks{0};
    std::atomic<unsigned> deepfilterBlocks{0};
    std::atomic<unsigned> speexBlocks{0};
    std::atomic<unsigned> filterErrors{0};

private:
    Filter filter_;
    std::unique_ptr<DenoiseState, decltype(&rnnoise_destroy)> rnnoise_{nullptr, rnnoise_destroy};
    std::unique_ptr<webrtc::AudioProcessing> webrtc_;
    std::unique_ptr<DFState, decltype(&df_free)> deepfilter_{nullptr, df_free};
    std::unique_ptr<SpeexPreprocessState, decltype(&speex_preprocess_state_destroy)>
        speex_{nullptr, speex_preprocess_state_destroy};
    const webrtc::StreamConfig webrtcFormat_{pcmRate, 1, false};
    std::array<std::int16_t, frameSamples> samples_{};
    // Буфер на первые пять минут измерений. Аудиопоток пишет каждый
    // элемент один раз и публикует его через receivedFrames.
    std::array<std::uint64_t, 5 * 60 * 50> timingNs_;
    // Оба аудиоколбэка работают в одном потоке тактирования моста.
    // Буфер аудио хранит один кадр.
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

int run(Filter filter) {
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

    const auto frames = speech.receivedFrames.load(std::memory_order_acquire);
    const auto timings = speech.timing(frames);
    const auto errors = speech.filterErrors.load();
    std::cout << "speech_frames=" << frames
              << " rnnoise_blocks=" << speech.rnnoiseBlocks.load()
              << " webrtc_ns_blocks=" << speech.webrtcBlocks.load()
              << " deepfilter_blocks=" << speech.deepfilterBlocks.load()
              << " speexdsp_blocks=" << speech.speexBlocks.load()
              << " filter_errors=" << errors
              << " timed_frames=" << timings.count
              << " processing_mean_us=" << timings.meanUs
              << " processing_p95_us=" << timings.p95Us
              << " processing_max_us=" << timings.maxUs << '\n';
    return connected && frames > 0 && errors == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc == 2 ? argv[1] : "";
    Filter filter;
    if (mode == "bypass")
        filter = Filter::bypass;
    else if (mode == "rnnoise")
        filter = Filter::rnnoise;
    else if (mode == "webrtc-ns")
        filter = Filter::webrtcNs;
    else if (mode == "deepfilter")
        filter = Filter::deepfilter;
    else if (mode == "speexdsp")
        filter = Filter::speexdsp;
    else {
        std::cerr << "Usage: rnnoise_service bypass|rnnoise|webrtc-ns|deepfilter|speexdsp\n";
        return 2;
    }
    try {
        return run(filter);
    } catch (const pj::Error& error) {
        std::cerr << error.info() << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
}
