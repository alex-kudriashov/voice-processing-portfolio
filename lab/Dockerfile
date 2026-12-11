# Собираем синхронный C API libDF из официального релиза.
FROM rust:1.79-bookworm AS deepfilter
COPY build/deepfilternet-0.5.6.tar.gz /tmp/deepfilternet.tar.gz
WORKDIR /opt/deepfilter
RUN tar -xzf /tmp/deepfilternet.tar.gz --strip-components=1 \
    && cargo rustc --locked --release -j 6 -p deep_filter \
        --no-default-features --features capi --lib --crate-type cdylib

# Собираем PJSIP для локальных звонков без звуковой карты и видео.
FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential pkg-config uuid-dev libopencore-amrwb-dev libvo-amrwbenc-dev \
    libspeex-dev libspeexdsp-dev
COPY build/pjproject-2.17.tar.gz /tmp/pjproject.tar.gz
RUN mkdir /tmp/pjproject && tar -xzf /tmp/pjproject.tar.gz \
    -C /tmp/pjproject --strip-components=1
WORKDIR /tmp/pjproject
# Связываем PJMEDIA и медиасервис с системной libspeexdsp.
RUN ./configure --prefix=/opt/pjproject --disable-video --disable-sound --disable-ssl \
    --with-external-speex \
    && make dep && make -j 6 && make install
# Из официального архива ETSI собираем библиотеку. Объектные файлы
# encoder.o и decoder.o исключаем: они содержат main консольных утилит.
FROM build AS evs-reference
RUN apt-get update && apt-get install -y --no-install-recommends unzip
COPY build/ts_126443v170000p0.zip /tmp/evs.zip
RUN mkdir /opt/evs && unzip -q /tmp/evs.zip -d /opt/evs \
    && cd /opt/evs/c-code && make -j 6 RELEASE=1 DEBUG=0 \
    && find build -name '*.o' ! -name encoder.o ! -name decoder.o -print0 \
       | xargs -0 ar rcs /opt/evs/libevs.a

# В клиент и сервис встраиваем адаптер EVS. Фильтры нужны только сервису.
FROM evs-reference AS applications
RUN apt-get update && apt-get install -y --no-install-recommends libwebrtc-audio-processing-dev \
    && rm -rf /var/lib/apt/lists/*
COPY build/rnnoise-0.2.tar.gz /tmp/rnnoise.tar.gz
RUN mkdir /tmp/rnnoise && tar -xzf /tmp/rnnoise.tar.gz -C /tmp/rnnoise --strip-components=1 \
    && cd /tmp/rnnoise && ./configure --prefix=/opt/rnnoise --disable-shared --disable-doc \
    && make -j 4 && make install
COPY lab/codec.hpp lab/evs_pjmedia.cpp lab/evs_reference.c lab/evs_reference.h /tmp/lab/
# Оставляем видимыми четыре функции обёртки. Внутренние имена EVS
# изолируем, чтобы они не конфликтовали с функциями других кодеков PJMEDIA.
RUN gcc -std=c99 -O2 -DRELEASE -I/opt/evs/c-code/lib_com \
    -I/opt/evs/c-code/lib_enc -I/opt/evs/c-code/lib_dec \
    -c /tmp/lab/evs_reference.c -o /tmp/evs_reference.o \
    && ld -r /tmp/evs_reference.o /opt/evs/libevs.a -o /tmp/evs_codec.o \
    && objcopy --keep-global-symbol=evs_reference_create --keep-global-symbol=evs_reference_destroy \
        --keep-global-symbol=evs_reference_encode --keep-global-symbol=evs_reference_decode /tmp/evs_codec.o
COPY wav_call.cpp /tmp/wav_call.cpp
COPY lab/rnnoise_service.cpp /tmp/lab/rnnoise_service.cpp
COPY --from=deepfilter /opt/deepfilter/target/release/libdf.so /usr/local/lib/
RUN PKG_CONFIG_PATH=/opt/pjproject/lib/pkgconfig:/opt/rnnoise/lib/pkgconfig sh -ec \
    'g++ -std=c++17 /tmp/wav_call.cpp /tmp/lab/evs_pjmedia.cpp /tmp/evs_codec.o -o /tmp/wav_call $(pkg-config --static --cflags --libs libpjproject) && \
     g++ -O2 -std=c++17 /tmp/lab/rnnoise_service.cpp /tmp/lab/evs_pjmedia.cpp /tmp/evs_codec.o -o /tmp/rnnoise_service $(pkg-config --static --cflags --libs libpjproject rnnoise webrtc-audio-processing speexdsp) -L/usr/local/lib -ldf'

# Финальный образ содержит приложения и службы стенда. Компилятор остаётся
# на этапе сборки. Команда по умолчанию проверяет маршрут без RNNoise.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    kamailio rtpengine-daemon python3 python3-numpy espeak-ng sox libstdc++6 libuuid1 \
    libopencore-amrwb0 libvo-amrwbenc0 libwebrtc-audio-processing1 libspeex1 libspeexdsp1 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=applications /tmp/wav_call /usr/local/bin/wav_call
COPY --from=applications /tmp/rnnoise_service /usr/local/bin/rnnoise_service
COPY --from=deepfilter /opt/deepfilter/target/release/libdf.so /usr/local/lib/
COPY --from=deepfilter /opt/deepfilter/models/DeepFilterNet3_onnx.tar.gz /opt/voip-lab/
RUN ldconfig
COPY lab/kamailio.cfg lab/rtpengine.conf /opt/voip-lab/
COPY lab/verify_call.py lab/compare_rnnoise.py /opt/voip-lab/
CMD ["python3", "/opt/voip-lab/verify_call.py"]
