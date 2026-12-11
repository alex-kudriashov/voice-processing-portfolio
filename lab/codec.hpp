#pragma once

#include <pjsua2.hpp>

namespace voipLab {

// Идентификатор PJMEDIA имеет вид «кодек / частота / каналы».
// Для профиля EVS в этом стенде частота RTP-часов равна частоте PCM кодека.
inline constexpr unsigned evsSampleRate = 16000;

struct SpeechCodec {
    const char* id;
    unsigned sampleRate;
};

// Все три процесса читают один параметр окружения. Без него выбирается EVS.
SpeechCodec selectedSpeechCodec();
void enableSpeechCodec(pj::Endpoint& endpoint, SpeechCodec selected);

} // namespace voipLab
