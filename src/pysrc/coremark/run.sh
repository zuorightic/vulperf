#!/usr/bin/env bash
# Run the native PyMTL CoreMark simulation speed test.
#
#   COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
#       bash pysrc/coremark/run.sh --max-cycles 20000
#
# Relative image paths are resolved against the calling directory. Budgets can
# also come from COREMARK_MAX_CYCLES / COREMARK_MAX_SECONDS / COREMARK_PROGRESS.
set -euo pipefail
: "${COREMARK_BIN:?COREMARK_BIN must name the ten-iteration flat binary}"
if [[ ! -r "$COREMARK_BIN" ]]; then
    echo "COREMARK_BIN is not readable: $COREMARK_BIN" >&2
    exit 2
fi
export COREMARK_BIN="$(realpath -- "$COREMARK_BIN")"
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
exec python3 main.py "$@"
