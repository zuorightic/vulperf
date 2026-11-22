#!/usr/bin/env bash
set -euo pipefail
: "${COREMARK_BIN:?COREMARK_BIN must name the ten-iteration flat binary}"
# Resolve a caller-relative image before changing to the build directory.
export COREMARK_BIN="$(realpath -- "$COREMARK_BIN")"
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
make build
exec ./obj_dir/coremark "$@"
