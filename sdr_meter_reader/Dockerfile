# Home Assistant builds this on the computer it runs on.
#   docker build --target test sdr_meter_reader    also runs the tests
FROM ghcr.io/home-assistant/base:3.25 AS build
# The RTL-SDR Blog V4L hears nothing with an older librtlsdr.
RUN apk add --no-cache build-base cmake samurai pkgconf \
    libusb-dev 'librtlsdr-dev>=2.0.3' mosquitto-dev cjson-dev mbedtls3-dev libmicrohttpd-dev
ARG BUILD_VERSION=dev
COPY src /src
RUN cmake -G Ninja -S /src -B /build -DAPP_VERSION="${BUILD_VERSION}" \
    && cmake --build /build --target sdr-meter-reader \
    && strip /build/sdr-meter-reader

FROM build AS test
RUN apk add --no-cache mosquitto mosquitto-clients openssl python3
COPY test /test
RUN cmake /build && cmake --build /build --target tests && ctest --test-dir /build --output-on-failure
RUN python3 /test/test_app.py --build /build --page /src/page/index.html

FROM ghcr.io/home-assistant/base:3.25
RUN apk add --no-cache ca-certificates cjson libmicrohttpd librtlsdr libusb mbedtls3 mosquitto-libs
COPY --from=build /build/sdr-meter-reader /usr/bin/
COPY src/page/index.html /usr/share/sdr-meter-reader/
COPY rootfs /
RUN chmod a+x /etc/services.d/sdr-meter-reader/* /usr/bin/find-mqtt-broker

# Home Assistant restarts the app if this fails and its watchdog is on.
HEALTHCHECK --interval=30s --timeout=10s --start-period=30s --start-interval=2s \
    CMD curl -sf -o /dev/null http://127.0.0.1:8099/api/status

ARG BUILD_VERSION=dev
ARG BUILD_ARCH=aarch64
LABEL io.hass.type="app" \
      io.hass.version="${BUILD_VERSION}" \
      io.hass.arch="${BUILD_ARCH}" \
      org.opencontainers.image.title="SDR Meter Reader" \
      org.opencontainers.image.source="https://github.com/kedube/ha-sdr-meter-reader" \
      org.opencontainers.image.licenses="Apache-2.0"
