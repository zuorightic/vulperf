#!/usr/bin/env python3
"""Compare CoreMark simulation efficiency: SystemC core vs Verilator SV core.

Runs both drivers on the same ten-iteration flat image (COREMARK_BIN) and prints
the reported cycles, simulated wall-clock time and cycles per wall second, plus
the speed ratios. The architectural fields (cycle count, retired instructions,
CPI, branch predictor counters and completion magic) must match exactly, which
also re-checks the SystemC core against the SystemVerilog core on a 4M-cycle
workload.

Two modes:

* default: compare the drivers as they are shipped - the SystemC one built by
  scsrc/coremark/Makefile, the Verilator one by svsrc/coremark/Makefile, each
  with its own default flags (Verilator's verilated.mk compiles the hot model
  files with `-Os`);
* --fair: rebuild the Verilator model with the same optimisation flags as the
  SystemC build (`-O3 [-march=native] -DNDEBUG`) before comparing, so both
  sides run at the same optimisation level.

    COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
        python3 scsrc/coremark/compare.py --fair --repeats 3
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
SYSTEMC_BIN = HERE / "obj_dir/coremark"
VERILATOR_BIN = ROOT / "svsrc/coremark/obj_dir/coremark"
VERILATOR_MK = ROOT / "svsrc/coremark/obj_dir/VCore.mk"
RTL = [ROOT / "svsrc/core/Core.sv", ROOT / "svsrc/core/BranchPredictor.sv",
       ROOT / "svsrc/core/MDU.sv", ROOT / "svsrc/core/FPU.sv",
       ROOT / "svsrc/core/FPDivSqrt.sv"]
VERILATOR_DRIVER = ROOT / "svsrc/coremark/main.cpp"

ARCHITECTURAL = ("cycles", "instret", "cpi", "branch_predictions", "branch_mispredictions",
                 "btb_hits", "magic")


def parse_result(line):
    fields = dict(re.findall(r"(\w+)=(\S+)", line))
    for key in ARCHITECTURAL + ("wall_seconds", "cycles_per_wall_second"):
        if key not in fields:
            raise SystemExit(f"missing {key} in result line: {line}")
    return fields


def run(binary, repeats):
    """Run a driver `repeats` times and keep the fastest wall time."""
    best = None
    for _ in range(repeats):
        result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=7200)
        if result.returncode != 0:
            raise SystemExit(f"{binary} failed ({result.returncode}): {result.stderr.strip()}")
        lines = [l for l in result.stdout.splitlines() if l.startswith("COREMARK_SIM_RESULT")]
        if not lines:
            raise SystemExit(f"{binary}: no COREMARK_SIM_RESULT line")
        fields = parse_result(lines[-1])
        if best is None or float(fields["wall_seconds"]) < float(best["wall_seconds"]):
            best = fields
    return best


def verilator_flags_from_mk(path):
    if not path.exists():
        return "unknown"
    for line in path.read_text().splitlines():
        if line.startswith("OPT_FAST"):
            return line.split("=", 1)[1].strip()
    return "unknown"


def systemc_flags():
    result = subprocess.run(["make", "-s", "-C", str(HERE), "flags"], text=True,
                            capture_output=True)
    return result.stdout.strip() if result.returncode == 0 else "unknown"


def build_verilator(flags, workdir):
    workdir.mkdir(parents=True, exist_ok=True)
    generate = ["verilator", "--cc", "--exe", "--top-module", "Core", "-Mdir", str(workdir),
                "-Wno-fatal", "-CFLAGS", "-std=c++17", *map(str, RTL), str(VERILATOR_DRIVER)]
    subprocess.run(generate, check=True, capture_output=True, text=True)
    make = ["make", "-f", "VCore.mk", "-j", str(os.cpu_count() or 2),
            f"OPT_FAST={flags}", f"OPT_SLOW={flags}", f"OPT_GLOBAL={flags}"]
    subprocess.run(make, cwd=workdir, check=True, capture_output=True, text=True)
    return workdir / "VCore"


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--no-build", action="store_true", help="reuse existing binaries")
    parser.add_argument("--fair", action="store_true",
                        help="rebuild Verilator with the SystemC optimisation flags")
    parser.add_argument("--native", type=int, default=1,
                        help="use -march=native in the fair Verilator build (default 1)")
    parser.add_argument("--repeats", type=int, default=3,
                        help="runs per model; the fastest wall time is reported (default 3)")
    parser.add_argument("--systemc-bin", type=Path, default=SYSTEMC_BIN)
    parser.add_argument("--verilator-bin", type=Path, default=VERILATOR_BIN)
    parser.add_argument("--keep-build", action="store_true",
                        help="keep the temporary fair Verilator build directory")
    args = parser.parse_args()

    image = os.environ.get("COREMARK_BIN")
    if not image:
        parser.error("COREMARK_BIN must name the ten-iteration flat binary")
    if not Path(image).is_file():
        parser.error(f"COREMARK_BIN is not a readable file: {image}")
    if args.repeats < 1:
        parser.error("--repeats must be >= 1")

    if not args.no_build:
        subprocess.run(["make", "-C", str(HERE), "build"], check=True)
        if not args.fair and not args.verilator_bin.exists():
            subprocess.run(["make", "-C", str(ROOT / "svsrc/coremark"), "build"], check=True)

    verilator_bin = args.verilator_bin
    verilator_note = f"shipped build (OPT_FAST={verilator_flags_from_mk(VERILATOR_MK)})"
    tmpdir = None
    if args.fair:
        flags = "-O3 -DNDEBUG" + (" -march=native" if args.native else "")
        tmpdir = Path(tempfile.mkdtemp(prefix="coremark_vlt_fair_"))
        verilator_bin = build_verilator(flags, tmpdir)
        verilator_note = f"fair rebuild (OPT_FAST={flags})"
    if not verilator_bin.exists():
        parser.error(f"missing Verilator driver {verilator_bin}")
    if not args.systemc_bin.exists():
        parser.error(f"missing SystemC driver {args.systemc_bin}; run 'make -C scsrc/coremark'")

    print(f"systemc  : {args.systemc_bin}\n{systemc_flags()}")
    print(f"verilator: {verilator_bin}\n           {verilator_note}")

    systemc = run(args.systemc_bin, args.repeats)
    verilator = run(verilator_bin, args.repeats)
    if tmpdir is not None and not args.keep_build:
        shutil.rmtree(tmpdir, ignore_errors=True)

    for key in ARCHITECTURAL:
        if systemc[key] != verilator[key]:
            print(f"architectural mismatch on {key}: systemc={systemc[key]} "
                  f"verilator={verilator[key]}", file=sys.stderr)
            return 1
    print(f"\narchitectural match on {', '.join(ARCHITECTURAL)}: "
          f"{systemc['cycles']} cycles, {systemc['instret']} retired, CPI {systemc['cpi']}")

    print(f"{'model':<14}{'best_s':>10}{'cycles_per_second':>20}{'vs_systemc':>12}")
    baseline = float(systemc["cycles_per_wall_second"])
    for name, fields in (("verilator-rtl", verilator), ("systemc-rtl", systemc)):
        speed = float(fields["cycles_per_wall_second"])
        print(f"{name:<14}{float(fields['wall_seconds']):>10.3f}{speed:>20.0f}"
              f"{speed / baseline:>11.2f}x")
    ratio = float(verilator["cycles_per_wall_second"]) / baseline
    print(f"SystemC is {ratio:.2f}x slower per simulated cycle "
          f"({baseline:,.0f} vs {float(verilator['cycles_per_wall_second']):,.0f} cycles/s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
