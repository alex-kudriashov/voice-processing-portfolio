# Обработка речи в реальном времени на C++

Учебный проект Александра Кудряшова по VoIP и обработке речи. Стенд показывает полный путь звука от входного WAV через SIP-вызов и RTP до записи на принимающей стороне. На одном входном сигнале можно сравнить G.711, AMR‑WB и EVS в двух режимах — с RNNoise и с обходом фильтра.

## Архитектура решения

```mermaid
flowchart LR
    WAV[Входной WAV] --> Caller[Клиент PJSUA2]
    Caller -->|RTP| Relay[rtpengine]
    Relay -->|RTP, первый участок| Voice[Сервис C++ / RNNoise]
    Voice -->|RTP, второй участок| Relay
    Relay -->|RTP| Receiver[Приёмник PJSUA2]
    Receiver --> Output[received.wav]
    Caller -. SIP .-> SIP[Kamailio]
    SIP -. SIP .-> Voice
    Voice -. SIP .-> SIP
    SIP -. SIP .-> Receiver
    SIP -. NG .-> Relay
```

Сервис C++ завершает входящий SIP-диалог и открывает отдельный диалог с приёмником. На каждом участке `rtpengine` ретранслирует RTP. В сервисе PJSUA2 декодирует звук в PCM, RNNoise обрабатывает его, затем PJSUA2 снова кодирует звук выбранным кодеком. Поддерживается также вызов через Kamailio и `rtpengine` без медиасервиса.

## Демонстрация

Стенд запускается в одном Linux-контейнере. Сигнализация и RTP проходят через loopback. Захваты можно открыть в Wireshark и проследить, как оффер и ответ SDP связывают кодек с типом полезной нагрузки RTP на обоих участках.

- [Входная речь с шумом](examples/synthetic/input-noisy.wav)
- [Принятая запись EVS без фильтра](examples/synthetic/evs/bypass/received.wav) и [с RNNoise](examples/synthetic/evs/rnnoise/received.wav)
- [Захват SIP/RTP для EVS с RNNoise](examples/synthetic/evs/rnnoise/sip-rtp.pcap)
- [Инструкция по сборке и запуску](docs/user-guide.md)

## Реализованные возможности

- Два клиента PJSUA2 из одного C++-приложения. Отправитель передаёт WAV, приёмник автоматически отвечает и записывает звук.
- Маршрутизация SIP через Kamailio и передача RTP через `rtpengine`.
- Выбор G.711 PCMU, AMR‑WB или EVS Primary WB 13,2 кбит/с для всего звонка.
- Обработка PCM на 48 кГц через RNNoise в направлении к приёмнику. Для парного сравнения тот же сервис поддерживает режим обхода.
- Автоматическая проверка SDP, типа полезной нагрузки и меток времени RTP. Для EVS дополнительно проверяется профиль Compact.
- Анализ захватов по SSRC. Скрипт считает пропуски номеров пакетов, дубли, перестановки и джиттер до и после `rtpengine`.
- Оценка фона, SI‑SDR, PESQ NB и DNSMOS P.835 на сохранённых записях.

## Сравнение на синтетической речи

Все три кодека получили один и тот же зашумлённый WAV. Это подтверждено совпадением SHA‑256 входа. Фон измерен в паузе перед речью, SI‑SDR — на выровненном речевом фрагменте. [Методика измерений](docs/evaluation.md)

Стрелка показывает переход от звонка без RNNoise к звонку с RNNoise. PESQ рассчитан в узкополосном режиме на 8 кГц для всех трёх кодеков. DNSMOS OVRL — общая оценка качества по модели P.835 на 16 кГц. [Отчёт по синтетической речи с DNSMOS SIG и BAK](examples/quality-metrics.json)

| Кодек | Речь | Фон, dBFS | Снижение фона, дБ | SI‑SDR, дБ | Δ SI‑SDR, дБ | PESQ NB | DNSMOS OVRL |
|---|---|---:|---:|---:|---:|---:|---:|
| [G.711 PCMU](examples/synthetic/g711/comparison.json) | Синтетическая | −28,93 → −75,90 | 46,97 | 4,95 → 8,78 | +3,83 | 1,32 → 1,43 | 1,82 → 2,71 |
| [AMR‑WB](examples/synthetic/amr-wb/comparison.json) | Синтетическая | −31,93 → −62,23 | 30,30 | 2,12 → 2,16 | +0,04 | 1,41 → 1,51 | 2,15 → 3,16 |
| [EVS](examples/synthetic/evs/comparison.json) | Синтетическая | −29,77 → −95,06 | 65,29 | 4,13 → 4,82 | +0,69 | 1,48 → 1,60 | 2,18 → 2,95 |



## Технологии

| Направление | Технологии |
|---|---|
| Приложения | C++17, PJSIP / PJSUA2, PJMEDIA |
| Сигнализация и транспорт | SIP, SDP, RTP, Kamailio, rtpengine |
| Кодеки | G.711 PCMU, AMR‑WB, EVS Primary WB, адаптер EVS для PJMEDIA |
| Обработка речи | RNNoise 0.2, PCM 48 кГц |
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
