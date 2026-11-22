#!/usr/bin/env bash
# ChiselSim ISA-vector runner.  Options are intentionally parallel to
# svsrc/isatest/run.py: filter, memory backpressure, and cycle limit.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
FILTER='*.json'
WAIT=0
LIMIT=20000
while (($#)); do
  case "$1" in
    --filter) FILTER=$2; shift 2 ;;
    --memory-wait) WAIT=$2; shift 2 ;;
    --max-cycles) LIMIT=$2; shift 2 ;;
    *) echo "usage: $0 [--filter GLOB] [--memory-wait N] [--max-cycles N]" >&2; exit 2 ;;
  esac
done
cd "$ROOT/chsrc"
sbt -batch "-Disa.tests=$ROOT/isatest" "-Disa.filter=$FILTER" "-Disa.memoryWait=$WAIT" "-Disa.maxCycles=$LIMIT" 'testOnly rv64.ISARegressionSpec'
