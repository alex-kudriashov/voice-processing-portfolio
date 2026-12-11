# Сборка и запуск

Команды выполняются в PowerShell из корня репозитория. Нужен Docker Desktop в режиме Linux-контейнеров. Node.js нужен для отдельного анализа захватов. Wireshark нужен только для их просмотра.

## Сборка

```powershell
New-Item -ItemType Directory -Force build | Out-Null
curl.exe --fail --location --output build/pjproject-2.17.tar.gz https://codeload.github.com/pjsip/pjproject/tar.gz/refs/tags/2.17
curl.exe --fail --location --output build/rnnoise-0.2.tar.gz https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz
curl.exe --fail --location --output build/ts_126443v170000p0.zip https://www.etsi.org/deliver/etsi_ts/126400_126499/126443/17.00.00_60/ts_126443v170000p0.zip
docker build --file lab/Dockerfile --tag voice-processing-portfolio:local .
```

## Вызов без медиасервиса

Команда запускает оба клиента, Kamailio и `rtpengine`, передаёт четыре тестовых тона и проверяет порядок тонов в записи. По умолчанию используется EVS. Для другого кодека добавьте `--env VOIP_LAB_CODEC=g711` или `--env VOIP_LAB_CODEC=amr-wb` перед именем образа.

```powershell
docker run --rm --network none --cap-drop ALL --cap-add NET_RAW `
  --mount "type=bind,source=$($PWD.Path),target=/work" voice-processing-portfolio:local
```

В `build/relay-<кодек>/` появятся `received.wav`, `sip-rtp.pcap`, `verification.json` и журналы процессов. `NET_RAW` нужен для захвата пакетов с loopback контейнера.

## Сравнение с RNNoise и без него

Для воспроизведения сравнения на озвучке Microsoft Pavel используйте готовую пару WAV из `examples/synthetic`. Она содержит эталон и зашумлённый вход, общий для всех трёх кодеков.

```powershell
foreach ($codec in 'g711', 'amr-wb', 'evs') {
  docker run --rm --network none --cap-drop ALL --cap-add NET_RAW `
    --env "VOIP_LAB_CODEC=$codec" `
    --mount "type=bind,source=$($PWD.Path),target=/work" voice-processing-portfolio:local `
    python3 /opt/voip-lab/compare_rnnoise.py --fixture-dir /work/examples/synthetic
  if ($LASTEXITCODE -ne 0) { throw "Сравнение с кодеком $codec завершилось ошибкой" }
}
```

В папках `build/compare-g711/`, `build/compare-amr-wb/` и `build/evs/` появятся отчёты, WAV и захваты двух звонков на каждый кодек. Для своей короткой записи подготовьте моно WAV, PCM 16 бит, 8 кГц, и передайте `--speech-wav /work/путь.wav` вместо `--fixture-dir`. Скрипт добавит тестовый шум и запишет результаты в `build/recorded-<кодек>/`.

## Анализ захватов

```powershell
node lab/rtp_diagnostics.mjs examples/synthetic/evs
```

Для другого кодека укажите его папку. Для просмотра в Wireshark откройте нужный `sip-rtp.pcap` и используйте фильтры `sip`, `sdp` и `rtp`.

## Оценка PESQ и DNSMOS

Отдельный образ устанавливает PESQ и ONNX Runtime и загружает модель DNSMOS из закреплённой ревизии с проверкой SHA‑256. Расчёт выполняется на CPU. По умолчанию он читает опубликованные WAV из `examples/synthetic/`. Повторно запускать звонки для этой оценки не требуется.

```powershell
docker build --file lab/Dockerfile.metrics --tag voice-processing-metrics:local .
New-Item -ItemType Directory -Force build | Out-Null
docker run --rm --network none `
  --mount "type=bind,source=$($PWD.Path),target=/work,readonly" `
  voice-processing-metrics:local | Set-Content -Encoding utf8 build/quality-metrics.json
if ($LASTEXITCODE -ne 0) { throw 'Оценка WAV завершилась ошибкой' }
```

Для оценки опубликованного образца живой речи используйте следующий запуск. [Набор записей](../examples/recorded/)

```powershell
docker run --rm --network none `
  --mount "type=bind,source=$($PWD.Path),target=/work,readonly" `
  voice-processing-metrics:local python /opt/voice-metrics/score_quality.py --dataset recorded |
  Set-Content -Encoding utf8 build/recorded-quality-metrics.json
if ($LASTEXITCODE -ne 0) { throw 'Оценка WAV завершилась ошибкой' }
```

Для своей записи разложите файлы так же: `reference.wav` лежит в `recorded/`, а `received-bypass.wav` и `received-rnnoise.wav` — в подпапках `g711/`, `amr-wb/` и `evs/`. Если набор расположен отдельно, передайте его родительскую папку внутри контейнера через `--examples-dir`. [Методика измерений](evaluation.md) · [Отчёт для синтетической речи](../examples/quality-metrics.json) · [Отчёт для живой речи](../examples/recorded/quality-metrics.json)
