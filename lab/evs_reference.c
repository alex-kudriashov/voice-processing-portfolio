// Этот слой преобразует PCM в полезную нагрузку EVS и обратно.
// RTP-заголовки, UDP-сокеты и SDP находятся в других частях стенда.
#include "evs_reference.h"
#include "prot.h"

#include <stdlib.h>
#include <string.h>

struct evs_reference {
    // Состояния должны жить дольше одного кадра: следующие блоки
    // опираются на историю предыдущих блоков этого медиапотока.
    Encoder_State encoder;
    Decoder_State decoder;
    Indice indices[MAX_NUM_INDICES];
};

struct evs_reference *evs_reference_create(void)
{
    struct evs_reference *ctx = calloc(1, sizeof(*ctx));
    if (!ctx)
        return NULL;

    ctx->encoder.ind_list = ctx->indices;
    // Фиксируем профиль стенда: широкополосный EVS Primary 13,2 кбит/с.
    // В нулевом состоянии дополнительные режимы, включая DTX, выключены.
    ctx->encoder.input_Fs = 16000;
    ctx->encoder.total_brate = ACELP_13k20;
    ctx->encoder.max_bwidth = WB;
    ctx->encoder.codec_mode = MODE1;
    ctx->encoder.last_codec_mode = MODE1;
    ctx->encoder.rf_fec_indicator = 1;
    init_encoder(&ctx->encoder);
    reset_indices_enc(&ctx->encoder);

    ctx->decoder.output_Fs = 16000;
    // Декодер получает биты полезной нагрузки из RTP, без файлового заголовка.
    ctx->decoder.bitstreamformat = VOIP_RTPDUMP;
    init_decoder(&ctx->decoder);
    reset_indices_dec(&ctx->decoder);
    return ctx;
}

void evs_reference_destroy(struct evs_reference *ctx)
{
    if (ctx) {
        // Сначала освобождаем внутренние ресурсы ETSI, затем сам контекст.
        destroy_encoder(&ctx->encoder);
        destroy_decoder(&ctx->decoder);
        free(ctx);
    }
}

int evs_reference_encode(struct evs_reference *ctx, const short *pcm, unsigned char *payload)
{
    // Эталонный кодер сначала выдаёт индексы. Сериализация упаковывает
    // их в битовый кадр. Промежуточный буфер рассчитан на любой режим ETSI,
    // но наружу этот адаптер пропускает только 33-байтовый Compact-кадр.
    unsigned char frame[(MAX_BITS_PER_FRAME + 7) / 8];
    Word16 bits = 0;
    evs_enc(&ctx->encoder, pcm, EVS_SAMPLES);
    indices_to_serial(&ctx->encoder, frame, &bits);
    reset_indices_enc(&ctx->encoder);
    if (bits != EVS_COMPACT_BYTES * 8)
        return 0;

    memcpy(payload, frame, EVS_COMPACT_BYTES);
    return 1;
}

void evs_reference_decode(struct evs_reference *ctx, const unsigned char *payload, short *pcm)
{
    // API ETSI принимает изменяемый входной буфер, поэтому копируем кадр.
    // Временный массив float рассчитан на максимальный размер синтеза ETSI.
    unsigned char frame[EVS_COMPACT_BYTES];
    float output[L_FRAME48k];
    memcpy(frame, payload, sizeof(frame));

    /* EVS Primary mode index 4: 13.2 kbit/s. No AMR-WB IO, DTX or channel-aware mode. */
    read_indices_from_djb(&ctx->decoder, frame, EVS_COMPACT_BYTES * 8, 0, 4, 1, 0, 0);
    evs_dec(&ctx->decoder, output, FRAMEMODE_NORMAL);
    // PJMEDIA получает только 320 отсчётов PCM 16 кГц. Счётчик
    // инициализационных кадров обновляется, как в эталонном декодере.
    syn_output(output, EVS_SAMPLES, pcm);
    if (ctx->decoder.ini_frame < MAX_FRAME_COUNTER)
        ++ctx->decoder.ini_frame;
}
