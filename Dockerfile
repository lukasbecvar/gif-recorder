# syntax=docker/dockerfile:1
#
# gif-recorder build container.
#
#   docker build --target artifact --output type=local,dest=dist .
#
# Builds on an older LTS base on purpose: the resulting binary links against
# an older glibc and therefore runs on current distributions as well.

ARG BASE_IMAGE=ubuntu:24.04

# ---------------------------------------------------------------------------
# toolchain: compilers + development headers (cached between builds)
# ---------------------------------------------------------------------------
FROM ${BASE_IMAGE} AS toolchain

ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        build-essential \
        cmake \
        ninja-build \
        pkg-config \
        libwayland-dev \
        libwayland-bin \
        wayland-protocols \
        libpipewire-0.3-dev \
        libdbus-1-dev \
        libx11-dev \
        libxext-dev \
        libxfixes-dev \
        dpkg-dev \
        file \
 && rm -rf /var/lib/apt/lists/*

# ---------------------------------------------------------------------------
# build: configure, compile and stage the install tree into /out
# ---------------------------------------------------------------------------
FROM toolchain AS build

ARG BUILD_TYPE=Release
ARG WITH_WAYLAND=ON
ARG WITH_X11=ON
ARG CLEAN=0
ARG VERSION=
ARG PACKAGE=0

WORKDIR /src
COPY . .

RUN --mount=type=cache,id=gif-recorder-build,target=/build \
    set -e; \
    if [ "${CLEAN}" = "1" ]; then rm -rf /build/* /build/.[!.]* 2>/dev/null || true; fi; \
    cmake -S /src -B /build -G Ninja \
        -DCMAKE_BUILD_TYPE=${BUILD_TYPE} \
        -DCMAKE_INSTALL_PREFIX=/usr \
        -DENABLE_WAYLAND=${WITH_WAYLAND} \
        -DENABLE_X11=${WITH_X11} \
        ${VERSION:+-DGIFREC_VERSION=${VERSION}}; \
    nice -n 19 cmake --build /build -j2; \
    DESTDIR=/out cmake --install /build; \
    cp /build/compile_commands.json /out/compile_commands.json; \
    if [ "${PACKAGE}" = "1" ]; then \
        rm -rf /build/_packages; \
        (cd /build && cpack -G DEB -B /build/_packages); \
        mkdir -p /out/packages && cp /build/_packages/*.deb /out/packages/; \
    fi

# ---------------------------------------------------------------------------
# test: build and run the unit tests
# ---------------------------------------------------------------------------
FROM toolchain AS test

WORKDIR /src
COPY . .

RUN --mount=type=cache,id=gif-recorder-test,target=/build \
    cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_TESTS=ON \
 && nice -n 19 cmake --build /build -j2 \
 && ctest --test-dir /build --output-on-failure

# ---------------------------------------------------------------------------
# artifact: just the files, exported to the host with --output
# ---------------------------------------------------------------------------
FROM scratch AS artifact
COPY --from=build /out/ /
