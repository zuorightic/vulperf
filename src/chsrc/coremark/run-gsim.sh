#!/usr/bin/env bash
set -euo pipefail
: "${COREMARK_BIN:?COREMARK_BIN must name the ten-iteration flat binary}"
export COREMARK_BIN="$(realpath -- "$COREMARK_BIN")"
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
: "${GSIM:=gsim}"
: "${GSIM_CXX:=clang++-19}"
command -v "$GSIM" >/dev/null
command -v "$GSIM_CXX" >/dev/null
sbt -batch 'runMain rv64.GenerateCoreCHIRRTL --target-dir generated/gsim'
make -C coremark -f Makefile.gsim build GSIM="$GSIM" GSIM_CXX="$GSIM_CXX"
exec coremark/gsim_build/coremark "$@"
