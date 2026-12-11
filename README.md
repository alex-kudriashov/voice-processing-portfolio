# Обработка речи в реальном времени на C++

Учебный проект Александра Кудряшова по VoIP и обработке речи. Стенд показывает полный путь звука от входного WAV через SIP-вызов и RTP до записи на принимающей стороне. На одном входном сигнале можно сравнить G.711, AMR‑WB и EVS в четырёх режимах: bypass, RNNoise, WebRTC NS и DeepFilterNet3.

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
- Обработка PCM на 48 кГц в направлении к приёмнику. Один медиапорт поддерживает bypass, RNNoise, WebRTC NS в режиме Moderate и DeepFilterNet3 через C API libDF.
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
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | Bypass | 1,87 | 1,72 | 4,98 | −30,40 | 0,25 | 0,43 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | RNNoise | 2,61 | 2,65 | 7,59 | −77,93 | 231,54 | 489,33 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | WebRTC NS | 2,13 | 2,48 | 6,40 | −42,28 | 77,02 | 152,59 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | DeepFilterNet3 | 2,19 | 2,92 | 9,23 | −200,00 | 1132,45 | 1871,70 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | Bypass | 1,99 | 1,72 | 0,65 | −33,61 | 0,26 | 0,45 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | RNNoise | 2,30 | 2,90 | 0,18 | −58,60 | 214,99 | 441,22 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | WebRTC NS | 2,22 | 2,65 | 1,99 | −45,43 | 73,36 | 153,54 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | DeepFilterNet3 | 2,41 | 3,12 | 1,90 | −83,34 | 1187,04 | 1948,25 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | Bypass | 2,00 | 2,37 | 3,50 | −31,17 | 0,21 | 0,39 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | RNNoise | 2,27 | 3,07 | 3,45 | −94,76 | 219,34 | 484,29 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | WebRTC NS | 2,00 | 2,74 | 4,03 | −43,43 | 88,47 | 178,96 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | DeepFilterNet3 | 2,23 | 3,04 | 4,92 | −96,15 | 1147,09 | 1718,33 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | Bypass | 1,42 | 1,46 | 5,03 | −29,72 | 0,27 | 0,44 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | RNNoise | 1,90 | 2,30 | 9,02 | −77,72 | 214,68 | 482,89 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | WebRTC NS | 1,42 | 2,44 | 6,38 | −41,61 | 72,22 | 101,68 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | DeepFilterNet3 | 2,01 | 2,33 | 11,26 | −200,00 | 1200,09 | 1973,04 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | Bypass | 1,49 | 1,75 | 2,41 | −33,07 | 0,26 | 0,42 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | RNNoise | 2,01 | 2,43 | 2,39 | −52,10 | 213,60 | 399,05 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | WebRTC NS | 1,50 | 2,13 | 2,96 | −44,64 | 93,97 | 190,97 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | DeepFilterNet3 | 2,20 | 2,44 | 3,71 | −83,31 | 1149,49 | 1911,30 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | Bypass | 1,46 | 1,62 | 3,95 | −30,61 | 0,26 | 0,42 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | RNNoise | 1,98 | 2,56 | 4,41 | −92,81 | 186,71 | 253,66 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | WebRTC NS | 1,43 | 2,37 | 4,20 | −42,34 | 86,87 | 184,52 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | DeepFilterNet3 | 1,90 | 2,47 | 4,68 | −96,16 | 1107,56 | 1886,50 |

Время указано на один входной PCM-кадр длительностью 20 мс. Среднее и p95 включают копирование PCM, преобразование отсчётов и обработку фильтром. Для bypass измеряется копирование кадра. Методика замера описана в [руководстве по оценке](docs/evaluation.md#сравнение-записей).

DeepFilterNet3 показал лучший SI‑SDR в пяти из шести сочетаний. На синтетической речи с AMR‑WB наибольшее значение у WebRTC NS (1,99 против 1,90 дБ). По PESQ NB DeepFilterNet3 лидировал в трёх сочетаниях, RNNoise — в остальных трёх. На живой речи с G.711 выбор метрики меняет лидера: DeepFilterNet3 получил лучшие SI‑SDR (11,26 дБ) и PESQ NB (2,01), а WebRTC NS — лучший DNSMOS OVRL (2,44 против 2,33). Значение −200 dBFS в строках DeepFilterNet3 для G.711 обозначает нижний предел расчёта при нулевых отсчётах в окне перед речью.

В этом прогоне p95 составил **1,72–1,97 мс** на кадр у DeepFilterNet3, **0,25–0,49 мс** у RNNoise и **0,10–0,19 мс** у WebRTC NS. Для каждого сочетания записи и кодека четыре режима выполнялись по очереди на одной vCPU Docker. Исходные записи на 8 кГц ограничивают выводы о качестве широкополосной речи.

## Технологии

| Направление | Технологии |
|---|---|
| Приложения | C++17, PJSIP / PJSUA2, PJMEDIA |
| Сигнализация и транспорт | SIP, SDP, RTP, Kamailio, rtpengine |
| Кодеки | G.711 PCMU, AMR‑WB, EVS Primary WB, адаптер EVS для PJMEDIA |
| Обработка речи | RNNoise 0.2, WebRTC Audio Processing 0.3, DeepFilterNet3 (libDF 0.5.6), PCM 48 кГц |
| Проверка | Python, NumPy, SoX, eSpeak NG, Node.js, Wireshark, PESQ, DNSMOS, ONNX Runtime |
| Сборка и запуск | Docker, Debian 12 |

## Документация и исходники

- [Архитектура и потоки данных](docs/architecture.md)
- [Руководство по сборке и запуску](docs/user-guide.md)
- [Методика измерений и разбор захватов](docs/evaluation.md)
- [Состав публичных материалов и сторонние компоненты](docs/publication.md)
- [Клиент PJSUA2](wav_call.cpp), [медиасервис](lab/rnnoise_service.cpp), [адаптер EVS](lab/evs_pjmedia.cpp)
- [Тестовые записи, захваты и отчёты](examples/synthetic)

## Статус

Самостоятельный учебный проект для портфолио по C++, VoIP и обработке речи. Демонстрация рассчитана на локальное воспроизведение в Docker.

## Контакты

- GitHub — [alex-kudriashov](https://github.com/alex-kudriashov)
