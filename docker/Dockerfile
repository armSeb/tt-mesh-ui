# Reproducible build environment for tt-mesh-ui
#   docker build -t tt-mesh-ui-build docker/
#   docker run --rm -v "$PWD":/work -u $(id -u):$(id -g) -e HOME=/tmp tt-mesh-ui-build make
FROM debian:bookworm
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential git ca-certificates python3 zip patch \
        gcc-arm-none-eabi libnewlib-arm-none-eabi \
        libc6-i386 \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /work
CMD ["make"]
