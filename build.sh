#!/usr/bin/env bash
#
# Build gif-recorder inside Docker and export the result to ./dist
#
#   ./build.sh              release build (incremental)
#   ./build.sh --clean      wipe caches first, full rebuild
#   ./build.sh --debug      debug build
#   ./build.sh --deb --rpm --arch   also build distribution packages
#

source "$(dirname "${BASH_SOURCE[0]}")/scripts/lib/common.sh"

BUILD_TYPE="Release"
CLEAN=0
WITH_WAYLAND=ON
WITH_X11=ON
NATIVE=0
PACKAGE=0
RPM=0
ARCH_PKG=0
VERSION_OVERRIDE=""

usage() {
    cat <<USAGE
${C_BOLD}Usage:${C_RESET} ./build.sh [options]

${C_BOLD}Options:${C_RESET}
  -c, --clean        Clean build (drop the compiler cache, rebuild everything)
  -d, --debug        Debug build (default: Release)
      --no-wayland   Build without the Wayland backend
      --no-x11       Build without the X11 backend
      --deb          Also build a Debian package (dist/*.deb)
      --rpm          Also build an RPM package on Fedora (dist/*.rpm)
      --arch         Also build an Arch Linux package (dist/*.pkg.tar.zst)
      --packages     Same as --deb --rpm --arch
      --version VER  Override the version (e.g. 1.2.0, used by CI releases)
      --native       Build on the host instead of Docker (needs dev packages)
  -h, --help         Show this help

The binary ends up in ${C_CYAN}dist/gif-recorder${C_RESET}.
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--clean)    CLEAN=1 ;;
        -d|--debug)    BUILD_TYPE="Debug" ;;
        --no-wayland)  WITH_WAYLAND=OFF ;;
        --no-x11)      WITH_X11=OFF ;;
        --native)      NATIVE=1 ;;
        --deb)         PACKAGE=1 ;;
        --rpm)         RPM=1 ;;
        --arch)        ARCH_PKG=1 ;;
        --packages)    PACKAGE=1; RPM=1; ARCH_PKG=1 ;;
        --version)     [[ $# -ge 2 ]] || fail "--version needs a value"; VERSION_OVERRIDE="$2"; shift ;;
        --version=*)   VERSION_OVERRIDE="${1#*=}" ;;
        -h|--help)     usage; exit 0 ;;
        *)             usage; fail "Unknown option: $1" ;;
    esac
    shift
done

START=$(date +%s)
VERSION="$(sed -nE 's/^ *VERSION ([0-9.]+)$/\1/p' "$ROOT_DIR/CMakeLists.txt" | head -n1)"
if [[ -n "$VERSION_OVERRIDE" ]]; then
    [[ "$VERSION_OVERRIDE" =~ ^[0-9][A-Za-z0-9.+~-]*$ ]] || fail "Invalid version: $VERSION_OVERRIDE"
    VERSION="$VERSION_OVERRIDE"
fi
MODE="$( ((NATIVE)) && echo native || echo docker )"
if (( NATIVE && (RPM || ARCH_PKG) )); then
    fail "--rpm and --arch are built in Docker and cannot be combined with --native"
fi
PACKAGES=()
(( PACKAGE )) && PACKAGES+=(.deb)
(( RPM )) && PACKAGES+=(.rpm)
(( ARCH_PKG )) && PACKAGES+=(.pkg.tar.zst)

banner "gif-recorder build" "version ${VERSION:-?} · ${MODE} · ${BUILD_TYPE}"
kv "Build type" "$BUILD_TYPE"
kv "Mode" "$MODE"
kv "Clean" "$( ((CLEAN)) && echo yes || echo no )"
kv "Wayland" "$WITH_WAYLAND"
kv "X11" "$WITH_X11"
kv "Version" "$VERSION"
kv "Packages" "$( ((${#PACKAGES[@]})) && echo "${PACKAGES[*]}" || echo none )"
kv "Output" "dist/"
echo

if (( CLEAN )); then
    step "Cleaning previous output"
    rm -rf "$DIST_DIR"
    ok "removed dist/"
    if (( NATIVE )); then
        rm -rf "$BUILD_DIR"
        ok "removed build/"
    fi
    step_done
fi

mkdir -p "$DIST_DIR"
rm -rf "$DIST_DIR/root"

if (( NATIVE )); then
    need cmake
    GENERATOR=()
    command -v ninja >/dev/null 2>&1 && GENERATOR=(-G Ninja)

    step "Configuring (CMake)"
    cmake -S "$ROOT_DIR" -B "$BUILD_DIR" "${GENERATOR[@]}" \
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
        -DCMAKE_INSTALL_PREFIX=/usr \
        -DENABLE_WAYLAND="$WITH_WAYLAND" \
        -DENABLE_X11="$WITH_X11" \
        -DGIFREC_VERSION="$VERSION" >/dev/null
    step_done

    step "Compiling"
    nice -n 19 cmake --build "$BUILD_DIR" -j2 2>&1 | sed -u "s/^/    ${C_DIM}│${C_RESET} /"
    step_done

    step "Staging install tree"
    DESTDIR="$DIST_DIR/root" cmake --install "$BUILD_DIR" >/dev/null
    cp "$BUILD_DIR/compile_commands.json" "$DIST_DIR/" 2>/dev/null || true
    if (( PACKAGE )); then
        (cd "$BUILD_DIR" && cpack -G DEB -B "$DIST_DIR/root/packages" >/dev/null)
    fi
    step_done
else
    need docker
    docker info >/dev/null 2>&1 || fail "Docker daemon is not reachable"

    NO_CACHE=()
    (( CLEAN )) && NO_CACHE=(--no-cache)

    step "Preparing toolchain image"
    DOCKER_BUILDKIT=1 docker build "${NO_CACHE[@]}" \
        --target toolchain \
        --tag "${IMAGE}:latest" \
        --progress=quiet \
        "$ROOT_DIR" >/dev/null
    ok "image ${IMAGE}:latest"
    step_done

    step "Compiling in container"
    LOG="$DIST_DIR/docker-build.log"
    if ! DOCKER_BUILDKIT=1 docker build \
            --target artifact \
            --build-arg BUILD_TYPE="$BUILD_TYPE" \
            --build-arg WITH_WAYLAND="$WITH_WAYLAND" \
            --build-arg WITH_X11="$WITH_X11" \
            --build-arg CLEAN="$CLEAN" \
            --build-arg VERSION="$VERSION" \
            --build-arg PACKAGE="$PACKAGE" \
            --progress=plain \
            --output "type=local,dest=$DIST_DIR/root" \
            "$ROOT_DIR" 2>&1 \
        | tee "$LOG" \
        | sed -unE 's/^#[0-9]+ [0-9.]+ (\[ *[0-9]+\/[0-9]+\] .*)$/\1/p; s/^#[0-9]+ [0-9.]+ (.*(error|warning):.*)$/\1/p' \
        | sed -u "s/^/    ${C_DIM}│${C_RESET} /"
    then
        echo
        warn "last lines of dist/docker-build.log:"
        tail -n 30 "$LOG" | sed "s/^/    ${C_RED}│${C_RESET} /" >&2
        fail "Docker build failed"
    fi
    ok "full log: dist/docker-build.log"
    if [[ -f "$DIST_DIR/root/compile_commands.json" ]]; then
        mv "$DIST_DIR/root/compile_commands.json" "$DIST_DIR/compile_commands.json"
    fi
    step_done
fi

step "Collecting artifacts"
BIN="$DIST_DIR/root/usr/bin/gif-recorder"
[[ -x "$BIN" ]] || fail "Binary not found: $BIN"
# copy + rename, so a running instance does not block the update
cp "$BIN" "$DIST_DIR/.gif-recorder.tmp"
mv -f "$DIST_DIR/.gif-recorder.tmp" "$DIST_DIR/gif-recorder"
SIZE=$(stat -c %s "$DIST_DIR/gif-recorder")
ok "dist/gif-recorder $(printf '%s(%s)%s' "$C_DIM" "$(human_size "$SIZE")" "$C_RESET")"
rm -f "$DIST_DIR"/*.deb
if (( PACKAGE )); then
    shopt -s nullglob
    debs=("$DIST_DIR"/root/packages/*.deb)
    shopt -u nullglob
    (( ${#debs[@]} )) || fail "No .deb package was produced"
    for deb in "${debs[@]}"; do
        mv "$deb" "$DIST_DIR/"
        ok "dist/$(basename "$deb") $(printf '%s(%s)%s' "$C_DIM" "$(human_size "$(stat -c %s "$DIST_DIR/$(basename "$deb")")")" "$C_RESET")"
    done
fi
rm -rf "$DIST_DIR/root/packages"
ok "dist/root/ $(printf '%s(install tree: binary, .desktop, icon, docs)%s' "$C_DIM" "$C_RESET")"
step_done

# Build a distribution package in its own container.
#   $1 = label, $2 = Dockerfile (relative to the project root)
build_distro_package() {
    local label="$1" dockerfile="$2"
    local out="$DIST_DIR/.pkg-$label" log="$DIST_DIR/docker-$label.log"
    step "Building $label package"
    rm -rf "$out"
    if ! DOCKER_BUILDKIT=1 docker build \
            --file "$ROOT_DIR/$dockerfile" \
            --target artifact \
            --build-arg VERSION="$VERSION" \
            ${NO_CACHE[@]+"${NO_CACHE[@]}"} \
            --progress=plain \
            --output "type=local,dest=$out" \
            "$ROOT_DIR" >"$log" 2>&1
    then
        warn "last lines of dist/$(basename "$log"):"
        tail -n 30 "$log" | sed "s/^/    ${C_RED}│${C_RESET} /" >&2
        fail "$label package build failed"
    fi
    local f found=0
    for f in "$out"/*; do
        [[ -f "$f" ]] || continue
        mv -f "$f" "$DIST_DIR/"
        found=1
        ok "dist/$(basename "$f") $(printf '%s(%s)%s' "$C_DIM" "$(human_size "$(stat -c %s "$DIST_DIR/$(basename "$f")")")" "$C_RESET")"
    done
    rm -rf "$out"
    (( found )) || fail "No $label package was produced"
    ok "full log: dist/$(basename "$log")"
    step_done
}

rm -f "$DIST_DIR"/*.rpm "$DIST_DIR"/*.pkg.tar.zst
(( RPM )) && build_distro_package rpm packaging/rpm/Dockerfile
(( ARCH_PKG )) && build_distro_package arch packaging/arch/Dockerfile

ELAPSED=$(( $(date +%s) - START ))
printf '%s%s✔ Build finished in %ss%s\n' "$C_GREEN" "$C_BOLD" "$ELAPSED" "$C_RESET"
printf '  Run it with: %s./dist/gif-recorder%s\n\n' "$C_CYAN" "$C_RESET"
