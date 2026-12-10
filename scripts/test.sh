#!/usr/bin/env bash
#
# Build and run the unit tests inside Docker.
#
#   scripts/test.sh

source "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

case "${1:-}" in
    -h|--help)
        printf '%sUsage:%s scripts/test.sh\n\nBuilds the test suite (Debug) in Docker and runs it with ctest.\n' "$C_BOLD" "$C_RESET"
        exit 0 ;;
    "") ;;
    *) fail "Unknown option: $1" ;;
esac

need docker
docker info >/dev/null 2>&1 || fail "Docker daemon is not reachable"

START=$(date +%s)
banner "gif-recorder tests" "unit tests · docker · Debug"

step "Building and running tests"
mkdir -p "$DIST_DIR"
LOG="$DIST_DIR/test.log"
if ! DOCKER_BUILDKIT=1 docker build \
        --target test \
        --no-cache-filter test \
        --progress=plain \
        "$ROOT_DIR" >"$LOG" 2>&1; then
    warn "last lines of dist/test.log:"
    tail -n 40 "$LOG" | sed "s/^/    ${C_RED}│${C_RESET} /" >&2
    fail "Tests failed"
fi
# show the test program's own output
sed -nE 's/^#[0-9]+ [0-9.]+ (.*(•|ok:|passed|Test #|tests passed).*)$/\1/p' "$LOG" \
    | sed "s/^/    ${C_DIM}│${C_RESET} /"
ok "full log: dist/test.log"
step_done

printf '%s%s✔ All tests passed in %ss%s\n\n' "$C_GREEN" "$C_BOLD" "$(( $(date +%s) - START ))" "$C_RESET"
