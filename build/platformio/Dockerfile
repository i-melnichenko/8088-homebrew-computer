# esptool for the host, because only the host sees the USB port.
FROM --platform=$BUILDPLATFORM debian:trixie-slim AS esptool
ADD --checksum=sha256:91ed98320f1f591ba9c2895bf3b85bdda1a64542447fc314547dbd67cd43623c \
    https://github.com/espressif/esptool/releases/download/v5.7.0/esptool-v5.7.0-macos-arm64.tar.gz /darwin-arm64.tar.gz
ADD --checksum=sha256:a4774eb68d458e8159e3035fd0c4a18542b7fca5bd06482cf258b33f587a77a9 \
    https://github.com/espressif/esptool/releases/download/v5.7.0/esptool-v5.7.0-macos-amd64.tar.gz /darwin-amd64.tar.gz
ADD --checksum=sha256:fdfca2b662987d76c0c22acee8ef0f07cb57e2e3a54d374cf17409bc14778e07 \
    https://github.com/espressif/esptool/releases/download/v5.7.0/esptool-v5.7.0-linux-aarch64.tar.gz /linux-arm64.tar.gz
ADD --checksum=sha256:f35ac7ab299b1fcdcf2a583ef447705dcc2409c48ecf34178bb30587253b042b \
    https://github.com/espressif/esptool/releases/download/v5.7.0/esptool-v5.7.0-linux-amd64.tar.gz /linux-amd64.tar.gz
RUN for platform in darwin-arm64 darwin-amd64 linux-arm64 linux-amd64; do \
        mkdir -p /opt/esptool/$platform \
        && tar -xzf /$platform.tar.gz -C /opt/esptool/$platform --strip-components=1 \
            --wildcards '*/esptool' '*/LICENSE' || exit 1; \
    done

FROM python:3.12-slim
RUN apt-get update \
    && apt-get install -y --no-install-recommends openssl \
    && rm -rf /var/lib/apt/lists/* \
    && pip install --no-cache-dir platformio==6.2.0
ENV HOME=/tmp PLATFORMIO_CORE_DIR=/opt/platformio PLATFORMIO_SETTING_ENABLE_TELEMETRY=no
# The platform of platformio.ini, so that a build downloads nothing. Of the compilers and
# libraries only those for the ESP32-S3 stay, PlatformIO still finds the RISC-V package.
RUN mkdir /tmp/project && cd /tmp/project \
    && pio project init --board esp32-s3-devkitc-1 -O platform=espressif32@6.9.0 -O framework=arduino \
    && pio pkg install \
    && cd /opt/platformio && rm -rf /tmp/project .cache \
    && find packages/framework-arduinoespressif32/tools/sdk -mindepth 1 -maxdepth 1 -type d ! -name esp32s3 -exec rm -rf {} + \
    && find packages/toolchain-riscv32-esp -mindepth 1 -maxdepth 1 ! -name .piopm ! -name package.json -exec rm -rf {} + \
    && chmod -R a+rX . && chmod a+rwX . appstate.json
COPY --from=esptool /opt/esptool/ /opt/esptool/
COPY scripts/*.py /scripts/
WORKDIR /work
