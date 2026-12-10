#!/usr/bin/env bash
# Shared helpers for the build scripts: colours, logging, step timing.

set -Eeuo pipefail
export LC_ALL="${LC_ALL:-C.UTF-8}"

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PROJECT="gif-recorder"
IMAGE="${PROJECT}-build"
DIST_DIR="${ROOT_DIR}/dist"
BUILD_DIR="${ROOT_DIR}/build"

if [[ -t 1 && -z "${NO_COLOR:-}" ]]; then
    C_RESET=$'\e[0m'; C_BOLD=$'\e[1m'; C_DIM=$'\e[2m'
    C_RED=$'\e[31m'; C_GREEN=$'\e[32m'; C_YELLOW=$'\e[33m'
    C_BLUE=$'\e[34m'; C_MAGENTA=$'\e[35m'; C_CYAN=$'\e[36m'
else
    C_RESET=""; C_BOLD=""; C_DIM=""; C_RED=""; C_GREEN=""
    C_YELLOW=""; C_BLUE=""; C_MAGENTA=""; C_CYAN=""
fi

banner() {
    local title="$1" sub="${2:-}"
    local width=60
    local line; line="$(printf '─%.0s' $(seq 1 "$width"))"
    _banner_row() { # pads by characters, not bytes (UTF-8 safe)
        local text="$1" style="$2"
        local pad=$((width - 2 - ${#text}))
        (( pad < 0 )) && pad=0
        printf '%s│%s %s%s%s%*s %s│%s\n' "$C_MAGENTA" "$C_RESET" "$style" "$text" "$C_RESET" "$pad" "" "$C_MAGENTA" "$C_RESET"
    }
    printf '\n%s╭%s╮%s\n' "$C_MAGENTA" "$line" "$C_RESET"
    _banner_row "$title" "$C_BOLD"
    [[ -n "$sub" ]] && _banner_row "$sub" "$C_DIM"
    printf '%s╰%s╯%s\n\n' "$C_MAGENTA" "$line" "$C_RESET"
}

info()    { printf '  %s•%s %s\n' "$C_BLUE" "$C_RESET" "$*"; }
ok()      { printf '  %s✔%s %s\n' "$C_GREEN" "$C_RESET" "$*"; }
warn()    { printf '  %s!%s %s\n' "$C_YELLOW" "$C_RESET" "$*" >&2; }
fail()    { printf '\n  %s✖ %s%s\n\n' "$C_RED$C_BOLD" "$*" "$C_RESET" >&2; exit 1; }
kv()      { printf '    %s%-14s%s %s\n' "$C_DIM" "$1" "$C_RESET" "$2"; }

_STEP_NO=0
_STEP_START=0
step() {
    _STEP_NO=$((_STEP_NO + 1))
    _STEP_START=$(date +%s)
    printf '%s[%d]%s %s%s%s\n' "$C_CYAN$C_BOLD" "$_STEP_NO" "$C_RESET" "$C_BOLD" "$*" "$C_RESET"
}
step_done() {
    local elapsed=$(( $(date +%s) - _STEP_START ))
    printf '  %s✔ done%s %s(%ss)%s\n\n' "$C_GREEN" "$C_RESET" "$C_DIM" "$elapsed" "$C_RESET"
}

need() {
    command -v "$1" >/dev/null 2>&1 || fail "Required command '$1' not found"
}

human_size() {
    local bytes="$1"
    if   (( bytes >= 1048576 )); then printf '%d.%d MiB' $((bytes / 1048576)) $(((bytes % 1048576) * 10 / 1048576))
    elif (( bytes >= 1024 ));    then printf '%d KiB' $((bytes / 1024))
    else printf '%d B' "$bytes"; fi
}

trap 'fail "Command failed (line $LINENO): $BASH_COMMAND"' ERR
