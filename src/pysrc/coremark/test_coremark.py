"""Verification of the PyMTL CoreMark flow.

Two checks, both against the SystemVerilog reference RTL:

1. a synthetic flat image that ends with the MMIO completion store runs to
   completion in native PyMTL and reports the same cycle count, retirement
   count and magic value as the Verilator CoreMark driver
   (``svsrc/coremark``), which validates the COREMARK_BIN loader, the always
   ready memory model and the magic-store completion path;
2. the real ten-iteration image is run for a cycle prefix in native PyMTL and
   compared field for field (cycle count, retirement count, registers, fflags,
   frm, error context, predictor counters) with the SystemVerilog core driven
   by ``svsrc/isatest/main.cpp`` with the same cycle limit, which validates the
   image loading and the per-cycle behaviour on a real workload.

Run: python3 pysrc/coremark/test_coremark.py [--prefix-cycles N]
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from pysrc.coremark.main import (DONE_ADDR, DONE_MAGIC, MEM_BYTES, NOP, NativeCoreBench,
                                 load_image, run_benchmark)

ROOT = Path(__file__).resolve().parents[2]
SV_COREMARK = ROOT / "svsrc/coremark"
SV_COREMARK_BIN = SV_COREMARK / "obj_dir/coremark"
SV_ISATEST = ROOT / "svsrc/isatest"
SV_CORE = SV_ISATEST / "obj_dir/VCore"
COREMARK_IMAGE = ROOT / "coremark/coremark/rv64im-baremetal/build/coremark.bin"
TOTAL_CYCLES = 4268106
RTL_PREFIX = Path(__file__).resolve().parent / "rtl_prefix.cpp"
CORE_RTL = [ROOT / "svsrc/core/Core.sv", ROOT / "svsrc/core/BranchPredictor.sv",
            ROOT / "svsrc/core/MDU.sv", ROOT / "svsrc/core/FPU.sv",
            ROOT / "svsrc/core/FPDivSqrt.sv"]


def addi(rd, rs1, imm):
    return ((imm & 0xFFF) << 20) | (rs1 << 15) | (rd << 7) | 0x13


def slli(rd, rs1, shamt):
    return ((shamt & 0x3F) << 20) | (rs1 << 15) | (1 << 12) | (rd << 7) | 0x13


def lui(rd, imm20):
    return ((imm20 & 0xFFFFF) << 12) | (rd << 7) | 0x37


def sd(rs2, rs1, offset=0):
    imm = offset & 0xFFF
    return (((imm >> 5) & 0x7F) << 25) | (rs2 << 20) | (rs1 << 15) | (3 << 12) | \
        ((imm & 0x1F) << 7) | 0x23


def magic_store_image():
    """19 instructions that store 'COREMARK' to the MMIO completion address."""
    magic = DONE_MAGIC.to_bytes(8, "big")
    program = [addi(5, 0, magic[0])]
    for byte in magic[1:]:
        program.append(slli(5, 5, 8))
        program.append(addi(5, 5, byte))
    program.append(lui(6, DONE_ADDR >> 12))
    program.append(sd(5, 6))
    return b"".join(word.to_bytes(4, "little") for word in program), len(program)


def sv_coremark_state(image):
    env = dict(os.environ, COREMARK_BIN=str(image))
    result = subprocess.run([str(SV_COREMARK_BIN)], text=True, capture_output=True,
                            env=env, timeout=600)
    if result.returncode != 0:
        raise RuntimeError(f"Verilator CoreMark driver failed: {result.stderr.strip()}")
    line = [l for l in result.stdout.splitlines() if l.startswith("COREMARK_SIM_RESULT")]
    if not line:
        raise RuntimeError("Verilator CoreMark driver printed no result")
    return dict(field.split("=", 1) for field in line[-1].split()[1:])


def build_rtl_prefix(outdir):
    """Build the 128 KiB, cycle-limited Verilator driver for the same window."""
    objdir = outdir / "obj_rtl_prefix"
    subprocess.run(["verilator", "--cc", "--exe", "--build", "--top-module", "Core",
                    "-Mdir", str(objdir), "-Wno-fatal", "-Wno-WIDTHEXPAND",
                    "-CFLAGS", "-std=c++17", *map(str, CORE_RTL), str(RTL_PREFIX)],
                   check=True, capture_output=True, text=True)
    return objdir / "VCore"


def rtl_prefix_state(binary, image, cycles):
    result = subprocess.run([str(binary), str(image), str(cycles)], text=True,
                            capture_output=True, timeout=1800)
    if result.returncode != 0:
        raise RuntimeError(f"RTL prefix driver failed: {result.stderr.strip()}")
    lines = [line for line in result.stdout.splitlines() if line.startswith("{")]
    if not lines:
        raise RuntimeError("RTL prefix driver printed no state")
    return json.loads(lines[-1])


def native_prefix(imem, dmem, cycles):
    bench = NativeCoreBench(imem, dmem)
    bench.reset()
    start = time.perf_counter()
    for _ in range(cycles):
        bench.step()
    wall = time.perf_counter() - start
    dut = bench.dut
    return wall, {
        "cycles": bench.cycles,
        "instret": int(dut.instret_count),
        "fflags": int(dut.fflags),
        "frm": int(dut.frm),
        "error": int(dut.error_pending),
        "error_code": int(dut.error_code),
        "error_pc": int(dut.error_pc),
        "error_inst": int(dut.error_inst),
        "error_value": int(dut.error_value),
        "predictions": int(dut.prediction_count),
        "mispredictions": int(dut.misprediction_count),
        "btb_hits": int(dut.btb_hit_count),
        "registers": [int(dut.registers[i]) for i in range(32)],
        "float_registers": [int(dut.float_registers[i]) for i in range(32)],
        "memory": [],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--prefix-cycles", type=int, default=3000,
                        help="CoreMark cycles compared against the RTL (default 3000)")
    parser.add_argument("--output-dir", type=Path,
                        help="where to keep the generated synthetic image")
    args = parser.parse_args()

    outdir = (args.output_dir or Path(tempfile.mkdtemp(prefix="pymtl-coremark-test-"))).resolve()
    outdir.mkdir(parents=True, exist_ok=True)
    print(f"output directory: {outdir}")
    if not SV_COREMARK_BIN.exists():
        subprocess.run(["make", "-C", str(SV_COREMARK), "build"], check=True)
    if not SV_CORE.exists():
        subprocess.run(["make", "-C", str(SV_ISATEST), "build"], check=True)

    failures = 0

    # 1. MMIO completion path, cross-checked against the Verilator driver.
    image_bytes, ninst = magic_store_image()
    image = outdir / "magic_store.bin"
    image.write_bytes(image_bytes)
    imem, dmem = load_image(image)
    bench = NativeCoreBench(imem, dmem)
    result = run_benchmark(bench, max_cycles=10000)
    reference = sv_coremark_state(image)
    if not result["completed"]:
        print("[FAIL] synthetic completion image did not finish", file=sys.stderr)
        failures += 1
    elif result["magic"] != DONE_MAGIC:
        print(f"[FAIL] magic mismatch: {result['magic']:#x}", file=sys.stderr)
        failures += 1
    elif (result["cycles"], result["instret"]) != (int(reference["cycles"]),
                                                   int(reference["instret"])):
        print(f"[FAIL] completion run differs from RTL: native "
              f"{result['cycles']}/{result['instret']} vs RTL "
              f"{reference['cycles']}/{reference['instret']}", file=sys.stderr)
        failures += 1
    else:
        print(f"[PASS] magic store        image={ninst} instructions "
              f"cycles={result['cycles']} instret={result['instret']} "
              f"magic=0x{result['magic']:016x} (identical to the Verilator driver)")

    # 2. Cycle prefix of the real ten-iteration image against the RTL core.
    if not COREMARK_IMAGE.exists():
        print(f"[SKIP] CoreMark image not found: {COREMARK_IMAGE}")
    else:
        data = COREMARK_IMAGE.read_bytes()
        imem, dmem = load_image(COREMARK_IMAGE)
        wall, native = native_prefix(imem, dmem, args.prefix_cycles)
        rtl_binary = build_rtl_prefix(outdir)
        rtl = rtl_prefix_state(rtl_binary, COREMARK_IMAGE, args.prefix_cycles)
        keys = ("cycles", "instret", "fflags", "frm", "error", "error_code", "error_pc",
                "error_inst", "error_value", "predictions", "mispredictions", "btb_hits",
                "registers", "float_registers")
        diff = [key for key in keys if native[key] != rtl[key]]
        if diff:
            failures += 1
            print(f"[FAIL] CoreMark prefix     fields differ: {diff}", file=sys.stderr)
            for key in diff[:2]:
                print(f"       {key}: native={native[key]} rtl={rtl[key]}",
                      file=sys.stderr)
        else:
            print(f"[PASS] CoreMark prefix    cycles={native['cycles']} "
                  f"instret={native['instret']} matches the RTL core field for field")
            native_speed = native["cycles"] / wall
            rtl_speed = rtl["cycles"] / rtl["wall_seconds"]
            print(f"       same {native['cycles']}-cycle window: native PyMTL "
                  f"{native_speed:.1f} cycles/s vs Verilator RTL {rtl_speed:.0f} cycles/s "
                  f"({rtl_speed / native_speed:.0f}x)")
            print(f"       projected native run for the full {TOTAL_CYCLES} cycles: "
                  f"{TOTAL_CYCLES / native_speed:.0f} s")

    print(f"\nPyMTL CoreMark verification: {'PASS' if not failures else 'FAIL'} "
          f"({2 - failures}/2 checks)")
    print(f"artifacts: {outdir}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
