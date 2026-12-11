# Образец живой речи

Автор проекта записал технический текст о SIP, RTP и шумоподавлении на USB-микрофон Realtek. Запись сохраняет естественную акустику комнаты и служит основой для эталонного и зашумлённого WAV.

- [Образец речи](take-03-2s-pause.wav) — подготовленный фрагмент записи автора, PCM 24 бит, моно, 48 кГц.
- [speech-8k.wav](speech-8k.wav) — тот же фрагмент в PCM 16 бит, моно, 8 кГц, который подан тестовому сценарию.
- [Эталон](reference.wav) и [зашумлённый вход](input-noisy.wav) — подготовленная пара для эксперимента. Все 15 звонков получают один и тот же зашумлённый WAV.

| Кодек | Bypass | RNNoise | WebRTC NS | DeepFilterNet3 | SpeexDSP | Отчёт звонков |
|---|---|---|---|---|---|---|
| G.711 PCMU | [WAV](g711/received-bypass.wav) | [WAV](g711/received-rnnoise.wav) | [WAV](g711/received-webrtc-ns.wav) | [WAV](g711/received-deepfilter.wav) | [WAV](g711/received-speexdsp.wav) | [JSON](g711/comparison.json) |
| AMR‑WB | [WAV](amr-wb/received-bypass.wav) | [WAV](amr-wb/received-rnnoise.wav) | [WAV](amr-wb/received-webrtc-ns.wav) | [WAV](amr-wb/received-deepfilter.wav) | [WAV](amr-wb/received-speexdsp.wav) | [JSON](amr-wb/comparison.json) |
| EVS | [WAV](evs/received-bypass.wav) | [WAV](evs/received-rnnoise.wav) | [WAV](evs/received-webrtc-ns.wav) | [WAV](evs/received-deepfilter.wav) | [WAV](evs/received-speexdsp.wav) | [JSON](evs/comparison.json) |

Отчёты звонков содержат проверку SDP и RTP, уровень фона и SI‑SDR. Отдельный JSON содержит PESQ NB и DNSMOS P.835 с оценками SIG, BAK и OVRL. Все значения получены из приложенных WAV. [Отчёт PESQ и DNSMOS](quality-metrics.json) · [Сводная таблица](../../README.md#сравнение-на-синтетической-и-живой-речи)
