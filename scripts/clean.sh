#!/usr/bin/env bash
#
# Remove build output.
#
#   scripts/clean.sh          remove dist/ and build/
#   scripts/clean.sh --all    also remove the Docker image and compiler cache
#

source "$(dirname "${BASH_SOURCE[0]}")/lib/common.sh"

ALL=0
case "${1:-}" in
    -a|--all)  ALL=1 ;;
    -h|--help)
        cat <<USAGE
${C_BOLD}Usage:${C_RESET} scripts/clean.sh [--all]

  (no option)   remove ${C_CYAN}dist/${C_RESET} and ${C_CYAN}build/${C_RESET}
  -a, --all     also remove the Docker toolchain image and the build cache
USAGE
        exit 0 ;;
    "") ;;
    *) fail "Unknown option: $1" ;;
esac

banner "gif-recorder clean" "$( ((ALL)) && echo 'everything incl. Docker image + cache' || echo 'local build output' )"

step "Removing local build output"
for dir in "$DIST_DIR" "$BUILD_DIR"; do
    rel="${dir#"$ROOT_DIR"/}/"
    if [[ -e "$dir" ]]; then
        rm -rf "$dir"
        ok "removed $rel"
    else
        info "$rel ${C_DIM}(not present)${C_RESET}"
    fi
done
step_done

if (( ALL )); then
    need docker
    step "Removing Docker image and build cache"
    if docker image inspect "${IMAGE}:latest" >/dev/null 2>&1; then
        docker image rm -f "${IMAGE}:latest" >/dev/null
        ok "removed image ${IMAGE}:latest"
    else
        info "image ${IMAGE}:latest ${C_DIM}(not present)${C_RESET}"
    fi
    docker builder prune -f --filter type=exec.cachemount >/dev/null && ok "pruned BuildKit cache mounts"
    step_done
fi

printf '%s%s✔ Clean%s\n\n' "$C_GREEN" "$C_BOLD" "$C_RESET"
