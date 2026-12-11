// Адаптер реализует интерфейс кодека PJMEDIA поверх эталонного EVS.
// PJMEDIA продолжает отвечать за сетевой транспорт, RTP и согласование SDP.
#include "codec.hpp"
#include "evs_reference.h"

#include <pjmedia/errno.h>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace {

// Локальный идентификатор фабрики. На сети действует динамический PT,
// выбранный в SDP для конкретного диалога (в наших тестах это 96).
constexpr unsigned payloadType = 125;
constexpr unsigned pcmBytes = EVS_SAMPLES * sizeof(short);
static_assert(sizeof(short) == 2, "EVS reference expects signed 16-bit PCM");

pj_status_t openCodec(pjmedia_codec* codec, pjmedia_codec_param*) {
    // Каждому открытому экземпляру нужен собственный контекст ETSI.
    codec->codec_data = evs_reference_create();
    return codec->codec_data ? PJ_SUCCESS : PJ_ENOMEM;
}

pj_status_t closeCodec(pjmedia_codec* codec) {
    // Обнуление указателя позволяет повторно вызвать очистку из release.
    evs_reference_destroy(static_cast<evs_reference*>(codec->codec_data));
    codec->codec_data = nullptr;
    return PJ_SUCCESS;
}

pj_status_t parsePacket(pjmedia_codec*, void* packet, pj_size_t packetSize,
                        const pj_timestamp* timestamp, unsigned* count, pjmedia_frame* frames) {
    // PJMEDIA уже отделил RTP-заголовок. В Compact-режиме этого стенда
    // оставшиеся 33 байта составляют ровно один кадр, без разбора ToC.
    if (packetSize != EVS_COMPACT_BYTES || *count == 0)
        return PJ_EINVAL;
    frames[0] = {};
    frames[0].buf = packet;
    frames[0].size = packetSize;
    frames[0].type = PJMEDIA_FRAME_TYPE_AUDIO;
    frames[0].timestamp = *timestamp;
    *count = 1;
    return PJ_SUCCESS;
}

pj_status_t encode(pjmedia_codec* codec, const pjmedia_frame* input, unsigned capacity,
                   pjmedia_frame* output) {
    // Вход — 320 знаковых 16-битных отсчётов, выход — сжатый кадр.
    // Метку времени сохраняем, а номер RTP-пакета назначает PJMEDIA.
    if (!input->buf || input->size != pcmBytes || capacity < EVS_COMPACT_BYTES)
        return PJ_EINVAL;
    if (!evs_reference_encode(static_cast<evs_reference*>(codec->codec_data),
                              static_cast<const short*>(input->buf),
                              static_cast<unsigned char*>(output->buf)))
        return PJ_EINVAL;

    output->size = EVS_COMPACT_BYTES;
    output->type = PJMEDIA_FRAME_TYPE_AUDIO;
    output->timestamp = input->timestamp;
    return PJ_SUCCESS;
}

pj_status_t decode(pjmedia_codec* codec, const pjmedia_frame* input, unsigned capacity,
                   pjmedia_frame* output) {
    // Обратное преобразование с сохранением времени кадра для аудиотракта.
    if (!input->buf || input->size != EVS_COMPACT_BYTES || capacity < pcmBytes)
        return PJ_EINVAL;
    evs_reference_decode(static_cast<evs_reference*>(codec->codec_data),
                         static_cast<const unsigned char*>(input->buf),
                         static_cast<short*>(output->buf));
    output->size = pcmBytes;
    output->type = PJMEDIA_FRAME_TYPE_AUDIO;
    output->timestamp = input->timestamp;
    return PJ_SUCCESS;
}

// Порядок функций соответствует структуре pjmedia_codec_op. Последний
// слот — восстановление потерянного кадра; этот учебный адаптер его не задаёт.
pjmedia_codec_op codecOperations = {
    [](pjmedia_codec*, pj_pool_t*) -> pj_status_t { return PJ_SUCCESS; },
    openCodec, closeCodec,
    [](pjmedia_codec*, const pjmedia_codec_param*) -> pj_status_t { return PJ_SUCCESS; },
    parsePacket, encode, decode, nullptr,
};

pj_status_t supportsCodec(pjmedia_codec_factory*, const pjmedia_codec_info* info) {
    if (info->type == PJMEDIA_TYPE_AUDIO && info->clock_rate == voipLab::evsSampleRate &&
        info->channel_cnt == 1 && pj_stricmp2(&info->encoding_name, "EVS") == 0)
        return PJ_SUCCESS;
    return PJMEDIA_CODEC_EUNSUP;
}

pj_status_t defaults(pjmedia_codec_factory*, const pjmedia_codec_info*, pjmedia_codec_param* param) {
    // Параметры кадра использует PJMEDIA, а dec_fmtp публикует
    // настройки профиля в SDP: 13,2 кбит/с, WB, без DTX.
    *param = {};
    param->info.clock_rate = voipLab::evsSampleRate;
    param->info.channel_cnt = 1;
    param->info.avg_bps = param->info.max_bps = 13200;
    param->info.max_rx_frame_size = EVS_COMPACT_BYTES;
    param->info.frm_ptime = 20;
    param->info.pcm_bits_per_sample = 16;
    param->info.pt = payloadType;
    param->setting.frm_per_pkt = 1;
    param->setting.dec_fmtp.cnt = 3;
    param->setting.dec_fmtp.param[0] = {pj_str(const_cast<char*>("br")), pj_str(const_cast<char*>("13.2"))};
    param->setting.dec_fmtp.param[1] = {pj_str(const_cast<char*>("bw")), pj_str(const_cast<char*>("wb"))};
    param->setting.dec_fmtp.param[2] = {pj_str(const_cast<char*>("dtx")), pj_str(const_cast<char*>("0"))};
    return PJ_SUCCESS;
}

pj_status_t enumerate(pjmedia_codec_factory*, unsigned* count, pjmedia_codec_info* info) {
    // Фабрика объявляет ровно один профиль с одним аудиоканалом.
    if (*count == 0)
        return PJ_ETOOSMALL;
    *info = {PJMEDIA_TYPE_AUDIO, payloadType, pj_str(const_cast<char*>("EVS")),
             voipLab::evsSampleRate, 1};
    *count = 1;
    return PJ_SUCCESS;
}

pj_status_t allocate(pjmedia_codec_factory* factory, const pjmedia_codec_info*, pjmedia_codec** result) {
    // Здесь создаём объект PJMEDIA. Память и историю кодека выделит openCodec.
    auto* codec = new (std::nothrow) pjmedia_codec{};
    if (!codec)
        return PJ_ENOMEM;
    pj_list_init(codec);
    codec->op = &codecOperations;
    codec->factory = factory;
    *result = codec;
    return PJ_SUCCESS;
}

pj_status_t release(pjmedia_codec_factory*, pjmedia_codec* codec) {
    closeCodec(codec);
    delete codec;
    return PJ_SUCCESS;
}

pjmedia_codec_factory_op factoryOperations = {
    supportsCodec, defaults, enumerate, allocate, release,
    []() -> pj_status_t { return PJ_SUCCESS; }, // The static factory owns no resources.
};
pjmedia_codec_factory factory{};

} // namespace

voipLab::SpeechCodec voipLab::selectedSpeechCodec() {
    const char* value = std::getenv("VOIP_LAB_CODEC");
    const std::string_view name = value ? value : "evs";
    if (name == "evs")
        return {"EVS/16000/1", evsSampleRate};
    if (name == "amr-wb")
        return {"AMR-WB/16000/1", 16000};
    if (name == "g711")
        return {"PCMU/8000/1", 8000};
    throw std::invalid_argument("VOIP_LAB_CODEC must be g711, amr-wb or evs");
}

void voipLab::enableSpeechCodec(pj::Endpoint& endpoint, SpeechCodec selected) {
    // У PCMU и AMR-WB фабрики встроены в PJMEDIA. Для EVS добавляем свою.
    if (std::string_view(selected.id) == "EVS/16000/1") {
        auto* manager = pjmedia_endpt_get_codec_mgr(pjsua_get_pjmedia_endpt());
        pj_list_init(&factory);
        factory.op = &factoryOperations;
        if (pjmedia_codec_mgr_register_factory(manager, &factory) != PJ_SUCCESS)
            throw std::runtime_error("Cannot register the EVS codec in PJMEDIA");
    }

    // В каждом SDP оставляем один речевой кодек. Ошибка выбора видна
    // сразу при запуске, в том числе если сборка PJMEDIA сделана без AMR-WB.
    endpoint.codecSetPriority(selected.id, PJMEDIA_CODEC_PRIO_HIGHEST);
    for (const auto& codec : endpoint.codecEnum2()) {
        if (codec.codecId != selected.id)
            endpoint.codecSetPriority(codec.codecId, 0);
    }
}
