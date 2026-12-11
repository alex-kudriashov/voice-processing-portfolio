# Обработка речи в реальном времени на C++

Учебный проект Александра Кудряшова по VoIP и обработке речи. Стенд показывает полный путь звука от входного WAV через SIP-вызов и RTP до записи на принимающей стороне. На одном входном сигнале можно сравнить G.711, AMR‑WB и EVS в трёх режимах — bypass, RNNoise и WebRTC Noise Suppression.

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

[Прослушать записи на GitHub Pages](https://alex-kudriashov.github.io/voice-processing-portfolio/) · [Открыть страницу из локальной копии](index.html)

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
- Обработка PCM на 48 кГц в направлении к приёмнику. Один медиапорт поддерживает bypass, RNNoise и WebRTC NS в режиме Moderate.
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
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | Bypass | 1,87 | 1,72 | 4,98 | −30,40 | 0,36 | 0,50 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | RNNoise | 2,61 | 2,65 | 7,59 | −77,93 | 198,23 | 326,42 |
| Синтетическая | [G.711 PCMU](examples/synthetic/g711/comparison.json) | WebRTC NS | 2,13 | 2,48 | 6,40 | −42,28 | 80,89 | 161,75 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | Bypass | 1,99 | 1,72 | 0,65 | −33,61 | 0,16 | 0,32 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | RNNoise | 2,28 | 2,92 | 0,20 | −55,67 | 197,00 | 353,08 |
| Синтетическая | [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | WebRTC NS | 2,21 | 2,71 | 2,06 | −45,29 | 69,26 | 145,73 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | Bypass | 2,00 | 2,37 | 3,50 | −31,17 | 0,16 | 0,32 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | RNNoise | 2,27 | 3,09 | 3,45 | −94,84 | 183,70 | 238,61 |
| Синтетическая | [EVS](examples/synthetic/evs/comparison.json) | WebRTC NS | 2,00 | 2,75 | 4,04 | −43,55 | 67,05 | 90,17 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | Bypass | 1,42 | 1,46 | 5,03 | −29,72 | 0,21 | 0,39 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | RNNoise | 1,90 | 2,30 | 9,02 | −77,72 | 249,28 | 530,55 |
| Живая | [G.711 PCMU](examples/recorded/g711/comparison.json) | WebRTC NS | 1,42 | 2,42 | 6,38 | −41,61 | 70,99 | 107,97 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | Bypass | 1,49 | 1,75 | 2,41 | −33,07 | 0,22 | 0,41 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | RNNoise | 2,01 | 2,38 | 2,38 | −52,01 | 188,76 | 246,01 |
| Живая | [AMR‑WB](examples/recorded/amr-wb/comparison.json) | WebRTC NS | 1,50 | 2,23 | 2,93 | −44,71 | 68,41 | 144,93 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | Bypass | 1,46 | 1,62 | 3,95 | −30,61 | 0,15 | 0,31 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | RNNoise | 1,98 | 2,56 | 4,41 | −92,85 | 189,76 | 305,81 |
| Живая | [EVS](examples/recorded/evs/comparison.json) | WebRTC NS | 1,40 | 2,26 | 3,79 | −42,44 | 65,21 | 86,65 |

Время указано на один входной PCM-кадр длительностью 20 мс. Среднее и p95 включают копирование PCM, преобразование отсчётов и обработку фильтром. Для bypass измеряется копирование кадра. Методика замера описана в [руководстве по оценке](docs/evaluation.md#сравнение-записей).

RNNoise дал более высокий PESQ NB во всех шести сочетаниях речи и кодека. WebRTC NS получил более высокий SI‑SDR на AMR‑WB в обоих наборах и на EVS в синтетическом наборе. Оба фильтра повысили DNSMOS OVRL относительно bypass во всех шести сочетаниях.

В этом прогоне p95 WebRTC NS составил **87–162 мкс**, а p95 RNNoise — **239–531 мкс** на кадр. Замеры относятся к локальному запуску, в котором каждый набор из трёх режимов выполнялся на одной vCPU Docker.

## Технологии

| Направление | Технологии |
|---|---|
| Приложения | C++17, PJSIP / PJSUA2, PJMEDIA |
| Сигнализация и транспорт | SIP, SDP, RTP, Kamailio, rtpengine |
| Кодеки | G.711 PCMU, AMR‑WB, EVS Primary WB, адаптер EVS для PJMEDIA |
| Обработка речи | RNNoise 0.2, WebRTC Audio Processing 0.3, PCM 48 кГц |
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
