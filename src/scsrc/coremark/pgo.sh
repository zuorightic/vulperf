#!/usr/bin/env bash
# Two-pass profile-guided optimisation for the SystemC CoreMark driver.
#
#   COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
#       bash scsrc/coremark/pgo.sh
#
# Pass 1 builds an instrumented driver with the Makefile's optimisation
# settings, runs the ten-iteration image once to collect the profile, then pass
# 2 rebuilds with the profile applied and overwrites obj_dir/coremark. Works
# with clang++ (instr-profile) and g++ (gcov profile).
set -euo pipefail

: "${COREMARK_BIN:?COREMARK_BIN must name the ten-iteration flat binary}"
# Resolve the image relative to the caller before moving to the build dir.
export COREMARK_BIN="$(realpath -- "$COREMARK_BIN" 2>/dev/null || echo "$COREMARK_BIN")"
if [[ ! -r "$COREMARK_BIN" ]]; then
    echo "COREMARK_BIN is not readable: $COREMARK_BIN" >&2
    echo "note: 'make -C scsrc/coremark pgo' runs inside scsrc/coremark, so use an" >&2
    echo "      absolute path; 'bash scsrc/coremark/pgo.sh' resolves caller-relative" >&2
    echo "      paths instead." >&2
    exit 2
fi
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

SYSTEMC_HOME=${SYSTEMC_HOME:-/opt/systemc-3.0.2}
CXX=${CXX:-$(command -v clang++ || command -v g++)}
OPT=${OPT:-"-O3 -DNDEBUG"}
NATIVE=${NATIVE:-1}
LTO=${LTO:-1}
BASE="-std=c++17 ${OPT} -I${SYSTEMC_HOME}/include -I../core"
LINK="-L${SYSTEMC_HOME}/lib -lsystemc -Wl,-rpath,${SYSTEMC_HOME}/lib"
[[ "$NATIVE" == 1 ]] && BASE="$BASE -march=native"
PROF_DIR="obj_dir/pgo"
mkdir -p "$PROF_DIR"

echo "pgo: pass 1 (instrumented) with $CXX"
if [[ "$CXX" == *clang* ]]; then
    $CXX $BASE -fprofile-instr-generate -Wno-deprecated-declarations main.cpp \
        -o "$PROF_DIR/coremark-gen" $LINK
    LLVM_PROFILE_FILE="$PWD/$PROF_DIR/coremark.profraw" "$PROF_DIR/coremark-gen" >/dev/null
    llvm-profdata merge -o "$PROF_DIR/coremark.profdata" "$PROF_DIR/coremark.profraw"
    PROFILE="-fprofile-instr-use=$PWD/$PROF_DIR/coremark.profdata"
else
    $CXX $BASE -fprofile-generate="$PWD/$PROF_DIR" -Wno-deprecated-declarations main.cpp \
        -o "$PROF_DIR/coremark-gen" $LINK
    "$PROF_DIR/coremark-gen" >/dev/null
    PROFILE="-fprofile-use=$PWD/$PROF_DIR -fprofile-correction"
fi

echo "pgo: pass 2 (profile applied)"
[[ "$LTO" == 1 ]] && BASE="$BASE -flto"
$CXX $BASE $PROFILE -fno-plt -Wno-deprecated-declarations main.cpp \
    -o obj_dir/coremark $LINK

echo "pgo: built obj_dir/coremark"
./obj_dir/coremark
