#!/usr/bin/env bash
# VUL native CoreMark speed test: generate, build and run the simulator.
#
#   COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
#       bash vulsrc/coremark/run.sh
#
# The driver (vulsrc/CoreMarkMain.cpp) reads COREMARK_BIN, models the 128 KiB
# image with an always-ready data port and finishes on the MMIO magic store to
# 0x10000000, printing the same COREMARK_SIM_RESULT line as the RTL drivers.
#
# vulsimgen emits three build scripts; CONFIG picks one:
#   release (default) -> release.sh, -O3
#   default           -> build.sh,   -g -O2
#   debug             -> debug.sh,   sanitizers
# Set REBUILD=0 to reuse an existing build.
set -euo pipefail
: "${COREMARK_BIN:?COREMARK_BIN must name the ten-iteration flat binary}"
if [[ ! -r "$COREMARK_BIN" ]]; then
    echo "COREMARK_BIN is not readable: $COREMARK_BIN" >&2
    exit 2
fi
export COREMARK_BIN="$(realpath -- "$COREMARK_BIN")"
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
ROOT="$(cd ../.. && pwd)"
VULSIMGEN="${VULSIMGEN:-$ROOT/vultools/vulsimgen}"

case "${CONFIG:-release}" in
    release)          SCRIPT=release.sh; BIN=CoreMarkMain_O3 ;;
    default|o2)       SCRIPT=build.sh;   BIN=CoreMarkMain ;;
    debug)            SCRIPT=debug.sh;   BIN=CoreMarkMain_debug ;;
    *) echo "unknown CONFIG '${CONFIG}': use release, default or debug" >&2; exit 2 ;;
esac

# One build directory per configuration, so switching CONFIG does not wipe the
# other binaries (vulsimgen -f regenerates the whole output directory).
OUTDIR="${OUTDIR:-obj_dir/$CONFIG}"

if [[ "${REBUILD:-1}" != 0 || ! -x "$OUTDIR/$BIN" ]]; then
    "$VULSIMGEN" -m "$ROOT/vulsrc/CoreMarkMain.cpp" -l "$ROOT/vultools/vullib" \
        -o "$OUTDIR" -f >/dev/null
    (cd "$OUTDIR" && bash "$SCRIPT" >/dev/null)
fi
exec "$OUTDIR/$BIN" "$@"
