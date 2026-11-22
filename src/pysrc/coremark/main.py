"""PyMTL-native CoreMark simulation speed test, counterpart of svsrc/coremark.

Loads the same ten-iteration bare-metal flat image as the VUL, Verilator and
SystemC drivers (path from the COREMARK_BIN environment variable), runs it on
the PyMTL core in pysrc/core, and reports how fast the native Python simulation
executes the workload. A store to 0x10000000 with write mask 0xff and data
0x434f52454d41524b ("COREMARK") marks completion, exactly as in the RTL flows.

PyMTL's native simulation evaluates the whole design in Python, so the ten
iteration image (4,268,106 cycles) takes hours; the runner therefore stops on a
cycle or wall-clock budget and reports both the measured speed and the
projected time for the full run.

Environment:

  COREMARK_BIN           required, 1..131072 byte flat image
  COREMARK_MAX_CYCLES    simulation budget, 0 = unlimited (default 20000)
  COREMARK_MAX_SECONDS   wall-clock budget, 0 = unlimited (default 0)
  COREMARK_PROGRESS      print progress every N cycles to stderr (default 0)
  COREMARK_TOTAL_CYCLES  reference cycle count used for the projection
                         (default 4268106, the RTL result for this image)
"""
import argparse
import os
from pathlib import Path
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from pymtl3 import DefaultPassGroup

from pysrc.core.Core import Core

MEM_BYTES = 128 * 1024
DONE_ADDR = 0x10000000
DONE_MAGIC = 0x434F52454D41524B
NOP = 0x00000013
IMEM_WORDS = MEM_BYTES // 4
DEFAULT_TOTAL_CYCLES = 4268106


def load_image(path):
    """Build the independent instruction/data images of the flat binary."""
    data = Path(path).read_bytes()
    if not 0 < len(data) <= MEM_BYTES:
        raise ValueError(f"image size must be 1..{MEM_BYTES} bytes; got {len(data)}")
    dmem = bytearray(MEM_BYTES)
    dmem[:len(data)] = data
    imem = [NOP] * IMEM_WORDS
    for offset in range(0, len(data), 4):
        word = int.from_bytes(data[offset:offset + 4].ljust(4, b"\0"), "little")
        imem[offset // 4] = word
    return imem, dmem


class NativeCoreBench:
    """Native PyMTL testbench with the reference memory/handshake contract."""

    def __init__(self, imem, dmem):
        self.dut = Core()
        self.dut.apply(DefaultPassGroup())
        self.imem = imem
        self.mem = dmem
        self.cycles = 0
        self.instret = 0
        self.pc = 0
        self.magic = 0
        self.completed = False

    def reset(self):
        self.dut.rstn @= 0
        self.dut.ifetch_inst @= NOP
        self.dut.dmem_ready @= 0
        self.dut.dmem_rdata @= 0
        self.dut.sim_tick()  # reset edge
        self.dut.rstn @= 1
        self.dut.sim_eval_combinational()

    def step(self):
        """Run one clock cycle; return True once the completion store landed."""
        pc = int(self.dut.ifetch_addr)
        if (pc & 3) or pc // 4 >= len(self.imem):
            raise RuntimeError(f"invalid instruction fetch address: {pc:#x}")
        self.dut.ifetch_inst @= self.imem[pc // 4]
        self.dut.dmem_ready @= 1  # the CoreMark memory is always ready
        self.dut.dmem_rdata @= 0
        self.dut.sim_eval_combinational()

        addr = int(self.dut.dmem_addr)
        if int(self.dut.dmem_valid) and addr != DONE_ADDR:
            if (addr & 7) or addr > len(self.mem) - 8:
                raise RuntimeError(f"invalid data address: {addr:#x}")
            rdata = int.from_bytes(bytes(self.mem[addr:addr + 8]), "little")
            self.dut.dmem_rdata @= rdata
            self.dut.sim_eval_combinational()

        if int(self.dut.dmem_valid) and int(self.dut.dmem_ready) and int(self.dut.dmem_write):
            if addr == DONE_ADDR:
                self.magic = int(self.dut.dmem_wdata)
                if int(self.dut.dmem_wmask) != 0xFF or self.magic != DONE_MAGIC:
                    raise RuntimeError(
                        f"invalid completion write: wmask={int(self.dut.dmem_wmask):#04x} "
                        f"wdata={self.magic:#018x}")
                self.completed = True
            else:
                mask, data = int(self.dut.dmem_wmask), int(self.dut.dmem_wdata)
                for lane in range(8):
                    if mask >> lane & 1:
                        self.mem[addr + lane] = (data >> (8 * lane)) & 0xFF

        self.dut.sim_tick()
        self.cycles += 1
        self.instret = int(self.dut.instret_count)
        self.pc = int(self.dut.next_fetch_pc)
        if int(self.dut.error_pending):
            raise RuntimeError(
                f"core error code={int(self.dut.error_code)} "
                f"pc={int(self.dut.error_pc):#x} inst={int(self.dut.error_inst):#08x} "
                f"value={int(self.dut.error_value):#x} cycles={self.cycles}")
        return self.completed


def run_benchmark(bench, max_cycles=20000, max_seconds=0.0, progress=0, total_cycles=0):
    """Run until completion, the cycle budget or the wall-clock budget."""
    bench.reset()
    start = time.perf_counter()
    while True:
        if bench.step():
            break
        if max_cycles and bench.cycles >= max_cycles:
            break
        if max_seconds and (time.perf_counter() - start) >= max_seconds:
            break
        if progress and bench.cycles % progress == 0:
            elapsed = time.perf_counter() - start
            print(f"progress cycles={bench.cycles} instret={bench.instret} "
                  f"pc={bench.pc:#x} cycles_per_wall_second={bench.cycles / elapsed:.1f}",
                  file=sys.stderr, flush=True)
    wall = time.perf_counter() - start
    dut = bench.dut
    cpi = bench.cycles / bench.instret if bench.instret else 0.0
    predictions = int(dut.prediction_count)
    accuracy = 1.0 - int(dut.misprediction_count) / predictions if predictions else 0.0
    return {
        "cycles": bench.cycles,
        "wall_seconds": wall,
        "cycles_per_wall_second": bench.cycles / wall if wall > 0 else 0.0,
        "instret": bench.instret,
        "cpi": cpi,
        "branch_predictions": predictions,
        "branch_mispredictions": int(dut.misprediction_count),
        "btb_hits": int(dut.btb_hit_count),
        "branch_accuracy": accuracy,
        "magic": bench.magic,
        "completed": int(bench.completed),
        "pc": bench.pc,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--image", type=Path, default=os.environ.get("COREMARK_BIN"),
                        help="flat image (default: $COREMARK_BIN)")
    parser.add_argument("--max-cycles", type=int,
                        default=int(os.environ.get("COREMARK_MAX_CYCLES", 20000)),
                        help="cycle budget, 0 = unlimited")
    parser.add_argument("--max-seconds", type=float,
                        default=float(os.environ.get("COREMARK_MAX_SECONDS", 0)),
                        help="wall-clock budget, 0 = unlimited")
    parser.add_argument("--progress", type=int,
                        default=int(os.environ.get("COREMARK_PROGRESS", 0)),
                        help="print progress every N cycles")
    parser.add_argument("--total-cycles", type=int,
                        default=int(os.environ.get("COREMARK_TOTAL_CYCLES",
                                                   DEFAULT_TOTAL_CYCLES)),
                        help="reference cycle count for the completion projection")
    args = parser.parse_args()
    if not args.image:
        print("COREMARK_BIN is required and must name the ten-iteration flat binary",
              file=sys.stderr)
        return 2
    try:
        imem, dmem = load_image(args.image)
    except (OSError, ValueError) as error:
        print(f"cannot use COREMARK_BIN {args.image}: {error}", file=sys.stderr)
        return 2

    bench = NativeCoreBench(imem, dmem)
    result = run_benchmark(bench, args.max_cycles, args.max_seconds, args.progress,
                           args.total_cycles)
    print(f"PYMTL_COREMARK_SIM_RESULT cycles={result['cycles']} "
          f"wall_seconds={result['wall_seconds']:.6f} "
          f"cycles_per_wall_second={result['cycles_per_wall_second']:.1f} "
          f"instret={result['instret']} cpi={result['cpi']:.6f} "
          f"branch_predictions={result['branch_predictions']} "
          f"branch_mispredictions={result['branch_mispredictions']} "
          f"btb_hits={result['btb_hits']} branch_accuracy={result['branch_accuracy']:.6f} "
          f"magic=0x{result['magic']:016x} completed={result['completed']}")
    if not result["completed"]:
        speed = result["cycles_per_wall_second"]
        projected = args.total_cycles / speed if speed else 0.0
        print(f"PYMTL_COREMARK_PROGRESS cycles={result['cycles']} "
              f"instret={result['instret']} pc=0x{result['pc']:x} "
              f"cycle_budget={args.max_cycles} "
              f"projected_full_run_seconds={projected:.1f} "
              f"(reference total {args.total_cycles} cycles)", file=sys.stderr)
        if not args.max_cycles and not args.max_seconds:
            return 1  # unlimited budget but the program never signalled completion
    return 0


if __name__ == "__main__":
    sys.exit(main())
