# syntax=docker/dockerfile:1
#
# Builds the RPM package on Fedora. Run from the project root:
#
#   docker build -f packaging/rpm/Dockerfile --target artifact \
#       --build-arg VERSION=1.2.0 --output type=local,dest=dist .

ARG BASE_IMAGE=fedora:latest

FROM ${BASE_IMAGE} AS toolchain
RUN dnf -y install --setopt=install_weak_deps=False \
        rpm-build \
        redhat-rpm-config \
        gcc-c++ \
        cmake \
        ninja-build \
        pkgconf-pkg-config \
        wayland-devel \
        wayland-protocols-devel \
        pipewire-devel \
        dbus-devel \
        libX11-devel \
        libXext-devel \
        libXfixes-devel \
 && dnf clean all

FROM toolchain AS build
ARG VERSION
COPY . /src
RUN test -n "${VERSION}" \
 && rpmbuild -bb /src/packaging/rpm/gif-recorder.spec \
        --define "_topdir /rpmbuild" \
        --define "_sourcedir /src" \
        --define "app_version ${VERSION}" \
 && rpm -qpi /rpmbuild/RPMS/*/*.rpm \
 && rpm -qpl /rpmbuild/RPMS/*/*.rpm \
 && rpm -qpR /rpmbuild/RPMS/*/*.rpm

FROM scratch AS artifact
COPY --from=build /rpmbuild/RPMS/*/*.rpm /
