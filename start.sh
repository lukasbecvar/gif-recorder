#!/usr/bin/env bash
#
# Run gif-recorder from the project. Builds it first if needed.
#
#   ./start.sh                 run (build only if the binary is missing or outdated)
#   ./start.sh --rebuild       always build first
#   ./start.sh -- --verbose    everything after -- goes to gif-recorder
#

source "$(dirname "${BASH_SOURCE[0]}")/scripts/lib/common.sh"

REBUILD=0
APP_ARGS=()

usage() {
    cat <<USAGE
${C_BOLD}Usage:${C_RESET} ./start.sh [options] [-- gif-recorder options]

${C_BOLD}Options:${C_RESET}
  -r, --rebuild      Build before starting, even if the binary is up to date
  -v, --verbose      Start gif-recorder with debug output
  -h, --help         Show this help

Everything after ${C_CYAN}--${C_RESET} is passed to gif-recorder, e.g. ${C_CYAN}./start.sh -- --backend x11${C_RESET}
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -r|--rebuild) REBUILD=1 ;;
        -v|--verbose) APP_ARGS+=(--verbose) ;;
        -h|--help)    usage; exit 0 ;;
        --)           shift; APP_ARGS+=("$@"); break ;;
        *)            usage; fail "Unknown option: $1" ;;
    esac
    shift
done

BIN="$DIST_DIR/gif-recorder"

# Rebuild when the binary is missing or any source file is newer than it.
if (( ! REBUILD )); then
    if [[ ! -x "$BIN" ]]; then
        REBUILD=1
        REASON="binary not built yet"
    elif [[ -n "$(find "$ROOT_DIR/src" "$ROOT_DIR/CMakeLists.txt" "$ROOT_DIR/Dockerfile" \
                       "$ROOT_DIR/protocols" "$ROOT_DIR/assets" -newer "$BIN" -print -quit 2>/dev/null)" ]]; then
        REBUILD=1
        REASON="sources changed"
    fi
else
    REASON="requested"
fi

if (( REBUILD )); then
    info "Building first ${C_DIM}(${REASON})${C_RESET}"
    "$ROOT_DIR/build.sh"
fi

[[ -x "$BIN" ]] || fail "Binary not found: dist/gif-recorder"
if [[ -z "${WAYLAND_DISPLAY:-}" && -z "${DISPLAY:-}" ]]; then
    fail "No graphical session found (neither WAYLAND_DISPLAY nor DISPLAY is set)"
fi

SESSION="$([[ -n "${WAYLAND_DISPLAY:-}" ]] && echo Wayland || echo X11)"
printf '%s▶%s Starting %sgif-recorder%s %s(%s session%s)%s\n' \
    "$C_GREEN" "$C_RESET" "$C_BOLD" "$C_RESET" "$C_DIM" "$SESSION" \
    "$( ((${#APP_ARGS[@]})) && printf ', args: %s' "${APP_ARGS[*]}" )" "$C_RESET"

trap - ERR
exec "$BIN" "${APP_ARGS[@]}"
