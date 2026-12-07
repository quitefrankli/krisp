#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.."
experiment="$PWD/build/experiments/opendlss_nr"
mode=${1:-on}
case "$mode" in
    on|off) ;;
    *) echo 'Usage: bash scripts/experiments/opendlss_nr/run_head.sh [on|off]' >&2; exit 2 ;;
esac

args=(--assets "$experiment/head-assets" --model HumanHead/head.gltf)
if [[ $mode == on ]]; then
    args+=(--nr-backend "$experiment/upstream/build/libkrisp_nr_backend.so"
        --nr-model "$experiment/model"
        --nr-kernels "$experiment/upstream/build/shaders"
        --nr-strength 1)
fi

exec uv run krisp sandbox -- "${args[@]}"
