#ifndef VOIP_LAB_EVS_REFERENCE_H
#define VOIP_LAB_EVS_REFERENCE_H

// Узкий C-интерфейс к эталонной реализации ETSI. C++-адаптеру не нужны
// определения внутренних структур кодера и декодера.
#ifdef __cplusplus
extern "C" {
#endif

// 20 мс PCM при 16 кГц — 320 отсчётов. При 13,2 кбит/с такой же
// интервал даёт 264 сжатых бита, или 33 байта EVS Primary Compact.
enum { EVS_SAMPLES = 320, EVS_COMPACT_BYTES = 33 };

struct evs_reference;
// Каждый экземпляр хранит историю своего кодера и декодера между кадрами.
struct evs_reference *evs_reference_create(void);
void evs_reference_destroy(struct evs_reference *ctx);
// pcm содержит 320 отсчётов, payload — 33 байта. encode возвращает 1,
// если эталонный кодер выдал кадр заданного размера, и 0 в противном случае.
int evs_reference_encode(struct evs_reference *ctx, const short *pcm, unsigned char *payload);
void evs_reference_decode(struct evs_reference *ctx, const unsigned char *payload, short *pcm);

#ifdef __cplusplus
}
#endif

#endif
