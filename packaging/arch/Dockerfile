# syntax=docker/dockerfile:1
#
# Builds the Arch Linux package with makepkg. Run from the project root:
#
#   docker build -f packaging/arch/Dockerfile --target artifact \
#       --build-arg VERSION=1.2.0 --output type=local,dest=dist .

ARG BASE_IMAGE=archlinux:base-devel

FROM ${BASE_IMAGE} AS toolchain
RUN pacman -Syu --noconfirm --needed \
        cmake \
        ninja \
        pkgconf \
        wayland \
        wayland-protocols \
        libpipewire \
        dbus \
        libx11 \
        libxext \
        libxfixes \
 && pacman -Scc --noconfirm \
 && useradd -m builder

FROM toolchain AS build
ARG VERSION
COPY --chown=builder . /src
USER builder
WORKDIR /home/builder/pkg
RUN test -n "${VERSION}" \
 && mkdir -p /home/builder/out \
 && cp /src/packaging/arch/PKGBUILD . \
 && GIFREC_SRC=/src GIFREC_VERSION="${VERSION}" PKGDEST=/home/builder/out makepkg -f --noconfirm \
 && pacman -Qip /home/builder/out/*.pkg.tar.zst \
 && pacman -Qlp /home/builder/out/*.pkg.tar.zst

FROM scratch AS artifact
COPY --from=build /home/builder/out/*.pkg.tar.zst /
