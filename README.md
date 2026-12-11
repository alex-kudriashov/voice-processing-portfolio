# Обработка речи в реальном времени на C++

Учебный проект Александра Кудряшова по VoIP и обработке речи. Стенд показывает полный путь звука от входного WAV через SIP-вызов и RTP до записи на принимающей стороне. На одном входном сигнале можно сравнить G.711, AMR‑WB и EVS в пяти режимах — bypass, RNNoise, WebRTC NS, DeepFilterNet3 и SpeexDSP.

## Архитектура решения

```mermaid
flowchart LR
    WAV[Входной WAV] --> Caller[Клиент PJSUA2]
    Caller -->|RTP| Relay[rtpengine]
    Relay -->|RTP, первый участок| Voice[Сервис C++ / фильтр PCM]
    Voice -->|RTP, второй участок| Relay
    Relay -->|RTP| Receiver[Приёмник PJSUA2]
    Receiver --> Output[received.wav]
    Caller -. SIP .-> SIP[Kamailio]
    SIP -. SIP .-> Voice
    Voice -. SIP .-> SIP
    SIP -. SIP .-> Receiver
    SIP -. NG .-> Relay
```

Сервис C++ завершает входящий SIP-диалог и открывает отдельный диалог с приёмником. На каждом участке `rtpengine` ретранслирует RTP. В сервисе PJSUA2 декодирует звук в PCM, медиапорт применяет выбранный режим обработки, затем PJSUA2 снова кодирует звук выбранным кодеком. Поддерживается также вызов через Kamailio и `rtpengine` без медиасервиса.

## Демонстрация

[Прослушать записи на GitHub Pages](https://alex-kudriashov.github.io/voice-processing-portfolio/)

Стенд запускается в одном Linux-контейнере. Сигнализация и RTP проходят через loopback. Захваты можно открыть в Wireshark и проследить, как оффер и ответ SDP связывают кодек с типом полезной нагрузки RTP на обоих участках.

- [Озвучка Microsoft Pavel](examples/synthetic/speech-8k.wav) и [тот же фрагмент с тестовым шумом](examples/synthetic/input-noisy.wav)
- [Принятая запись EVS без фильтра](examples/synthetic/evs/bypass/received.wav) и [с RNNoise](examples/synthetic/evs/rnnoise/received.wav)
- [Захват SIP/RTP для EVS с RNNoise](examples/synthetic/evs/rnnoise/sip-rtp.pcap)
- [Живая речь — запись автора проекта, звонки и отчёты](examples/recorded/)
- [Инструкция по сборке и запуску](docs/user-guide.md)

## Реализованные возможности

- Два клиента PJSUA2 из одного C++-приложения. Отправитель передаёт WAV, приёмник автоматически отвечает и записывает звук.
- Маршрутизация SIP через Kamailio и передача RTP через `rtpengine`.
- Выбор G.711 PCMU, AMR‑WB или EVS Primary WB 13,2 кбит/с для всего звонка.
- Обработка PCM на 48 кГц в направлении к приёмнику. Один медиапорт поддерживает bypass, RNNoise, WebRTC NS в режиме Moderate, DeepFilterNet3 через C API libDF и шумоподавление SpeexDSP.
- Автоматическая проверка SDP, типа полезной нагрузки и меток времени RTP. Для EVS дополнительно проверяется профиль Compact.
- Анализ захватов по SSRC. Скрипт считает пропуски номеров пакетов, дубли, перестановки и джиттер до и после `rtpengine`.
- Оценка фона, SI‑SDR, PESQ NB и DNSMOS P.835 и замер времени обработки кадра PCM.

## Сравнение на синтетической и живой речи

Для каждого из двух образцов все три кодека получили один и тот же зашумлённый WAV. Это подтверждено совпадением SHA‑256 входа внутри каждого набора. Фон измерен в паузе перед речью, SI‑SDR — на выровненном речевом фрагменте. [Методика измерений](docs/evaluation.md)

**Синтетический образец** — технический текст о SIP, RTP и шумоподавлении, озвученный русским мужским голосом Microsoft Pavel.

PESQ рассчитан в узкополосном режиме на 8 кГц для всех трёх кодеков. DNSMOS OVRL — общая оценка качества по модели P.835 на 16 кГц. [JSON для синтетической речи](examples/quality-metrics.json) · [JSON для живой речи](examples/recorded/quality-metrics.json)

**Образец живой речи** записан автором проекта на USB-микрофон Realtek. Эталоном служит запись до добавления тестового шума, с естественной акустикой комнаты. Для стенда подготовлен фрагмент длительностью около 20 секунд в формате моно PCM на 8 кГц. Перед речью стенд добавляет отдельный интервал для измерения фона. [Исходный фрагмент и записи после звонков](examples/recorded/)

| Речь | Кодек | Режим | PESQ NB | DNSMOS OVRL | SI‑SDR, дБ | Фон, dBFS | Среднее, мкс | p95, мкс |
|---|---|---|---:|---:|---:|---:|---:|---:|
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | Bypass | 1,87 | 1,81 | 4,98 | −30,40 | 0,21 | 0,38 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | RNNoise | 2,61 | 2,65 | 7,59 | −77,93 | 250,78 | 563,67 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | WebRTC NS | 2,13 | 2,53 | 6,40 | −42,28 | 71,40 | 119,24 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | DeepFilterNet3 | 2,19 | 2,92 | 9,23 | −200,00 | 1174,28 | 1964,76 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | SpeexDSP | 2,39 | 2,59 | 8,07 | −43,16 | 69,76 | 147,88 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | Bypass | 1,99 | 1,72 | 0,65 | −33,61 | 0,18 | 0,35 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | RNNoise | 2,28 | 2,92 | 0,20 | −55,67 | 209,51 | 297,46 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | WebRTC NS | 2,21 | 2,66 | 2,05 | −45,28 | 77,21 | 162,07 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | DeepFilterNet3 | 2,38 | 3,06 | 1,88 | −83,46 | 1668,72 | 2925,41 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | SpeexDSP | 2,40 | 2,69 | 1,54 | −45,70 | 59,22 | 105,64 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | Bypass | 2,00 | 2,37 | 3,50 | −31,17 | 0,19 | 0,34 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | RNNoise | 2,27 | 3,07 | 3,45 | −94,67 | 202,11 | 258,94 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | WebRTC NS | 2,00 | 2,75 | 4,04 | −43,55 | 69,92 | 128,09 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | DeepFilterNet3 | 2,23 | 3,04 | 4,92 | −96,06 | 1256,59 | 1934,71 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | SpeexDSP | 2,15 | 2,78 | 4,52 | −42,96 | 58,23 | 101,87 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | Bypass | 1,42 | 1,46 | 5,03 | −29,72 | 0,21 | 0,38 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | RNNoise | 1,90 | 2,30 | 9,02 | −77,72 | 214,16 | 358,78 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | WebRTC NS | 1,42 | 2,44 | 6,38 | −41,61 | 81,07 | 164,90 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | DeepFilterNet3 | 2,01 | 2,33 | 11,26 | −200,00 | 1173,34 | 1830,86 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | SpeexDSP | 1,68 | 2,32 | 9,50 | −42,50 | 75,98 | 149,54 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | Bypass | 1,49 | 1,75 | 2,41 | −33,07 | 0,20 | 0,36 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | RNNoise | 2,01 | 2,42 | 2,39 | −52,10 | 217,63 | 427,78 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | WebRTC NS | 1,50 | 2,13 | 2,96 | −44,64 | 66,43 | 95,48 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | DeepFilterNet3 | 2,20 | 2,46 | 3,71 | −83,35 | 1493,22 | 2519,48 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | SpeexDSP | 1,69 | 2,23 | 3,75 | −44,94 | 57,20 | 81,88 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | Bypass | 1,46 | 1,62 | 3,95 | −30,61 | 0,18 | 0,36 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | RNNoise | 1,98 | 2,56 | 4,41 | −92,80 | 216,74 | 435,14 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | WebRTC NS | 1,43 | 2,37 | 4,20 | −42,34 | 69,02 | 129,52 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | DeepFilterNet3 | 1,90 | 2,50 | 4,68 | −96,12 | 1427,71 | 2458,09 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | SpeexDSP | 1,54 | 2,61 | 5,15 | −42,41 | 63,01 | 147,02 |

Время указано на один входной PCM-кадр длительностью 20 мс. Среднее и p95 включают копирование PCM, преобразование отсчётов и обработку фильтром. Для bypass измеряется копирование кадра. Методика замера описана в [руководстве по оценке](docs/evaluation.md#сравнение-записей).

SpeexDSP снизил уровень фона в паузе на **11,79–12,78 дБ** относительно bypass. SI‑SDR вырос во всех шести сочетаниях. На живой речи SpeexDSP получил наибольший SI‑SDR с AMR‑WB (**3,75 дБ**) и EVS (**5,15 дБ**).

PESQ NB и DNSMOS OVRL у SpeexDSP выросли относительно bypass во всех шести сочетаниях. На синтетической речи с AMR‑WB SpeexDSP получил наибольший PESQ NB (**2,40**). На живой речи с EVS у него наибольший DNSMOS OVRL (**2,61**), а самый высокий PESQ NB в этой группе получил RNNoise (**1,98**).

В этом прогоне p95 составил **82–150 мкс** на кадр у SpeexDSP, **95–165 мкс** у WebRTC NS, **259–564 мкс** у RNNoise и **1,83–2,93 мс** у DeepFilterNet3. Для каждого сочетания записи и кодека пять режимов выполнялись по очереди на одной vCPU Docker. Исходные записи на 8 кГц ограничивают выводы о качестве широкополосной речи.

## Технологии

| Направление | Технологии |
|---|---|
| Приложения | C++17, PJSIP / PJSUA2, PJMEDIA |
| Сигнализация и транспорт | SIP, SDP, RTP, Kamailio, rtpengine |
| Кодеки | G.711 PCMU, AMR‑WB, EVS Primary WB, адаптер EVS для PJMEDIA |
| Обработка речи | RNNoise 0.2, WebRTC Audio Processing 0.3, DeepFilterNet3 (libDF 0.5.6), SpeexDSP 1.2.1, PCM 48 кГц |
| Проверка | Python, NumPy, SoX, eSpeak NG, Node.js, Wireshark, PESQ, DNSMOS, ONNX Runtime |
| Сборка и запуск | Docker, Debian 12 |

## Документация и исходники

- [Архитектура и потоки данных](docs/architecture.md)
- [Как устроено шумоподавление](docs/filters/README.md)
- Описания фильтров — [RNNoise](docs/filters/rnnoise/README.md) · [WebRTC NS](docs/filters/webrtc-ns/README.md) · [DeepFilterNet3](docs/filters/deepfilternet3/README.md) · [SpeexDSP](docs/filters/speexdsp/README.md)
- [Руководство по сборке и запуску](docs/user-guide.md)
- [Методика измерений и разбор захватов](docs/evaluation.md)
- [Состав публичных материалов и сторонние компоненты](docs/publication.md)
- [Клиент PJSUA2](wav_call.cpp), [медиасервис](lab/rnnoise_service.cpp), [адаптер EVS](lab/evs_pjmedia.cpp)
- [Тестовые записи, захваты и отчёты](examples/synthetic)

## Статус

Самостоятельный учебный проект для портфолио по C++, VoIP и обработке речи. Демонстрация рассчитана на локальное воспроизведение в Docker.

## Контакты

- GitHub — [alex-kudriashov](https://github.com/alex-kudriashov)
