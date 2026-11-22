#!/usr/bin/env bash
# Run the SystemC CoreMark driver on the ten-iteration flat binary.
#
#   COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
#       bash scsrc/coremark/run.sh
set -euo pipefail
: "${COREMARK_BIN:?COREMARK_BIN must name the ten-iteration flat binary}"
if [[ ! -r "$COREMARK_BIN" ]]; then
    echo "COREMARK_BIN is not readable: $COREMARK_BIN" >&2
    exit 2
fi
# Resolve a caller-relative image before changing to the build directory.
export COREMARK_BIN="$(realpath -- "$COREMARK_BIN")"
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
make build
exec ./obj_dir/coremark "$@"
