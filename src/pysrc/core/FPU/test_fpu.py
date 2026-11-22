"""Native checks plus cycle-by-cycle comparison against the reference RTL.

Run: python3 pysrc/core/FPU/test_fpu.py [--output-dir /tmp/fpu-test]
     [--vectors svsrc/test/obj_dir/fpu_vectors.txt]

``svsrcnew/FPU.sv`` and ``svsrcnew/FPDivSqrt.sv`` are the backend-tuned
generation of the microarchitecture implemented here.  The stimulus is produced
by the native PyMTL model, checked against hand-computed results, latencies and
protocol rules, and then replayed into the translated PyMTL RTL and the
reference RTL at the same time: every cycle compares the outputs, the top-level
state and the internal pipeline registers (accumulator, packer, converter,
divider) of both designs.

The optional ``--vectors`` file is used as extra stimulus only; the reference
generation intentionally differs from the VUL float model that produced those
vectors in some corner cases, so their recorded results are not compared here.
Requires PyMTL3, Verilator and a C++ compiler; artifacts stay outside the repo.
"""
import argparse
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from pysrc.core.FPU import FPU, FPDivSqrt
from pysrc.core.FPU.translate import translate
from pymtl3 import DefaultPassGroup

ROOT = Path(__file__).resolve().parents[3]
FPU_INPUTS = dict(rstn=1, s1_valid=1, s1_inst=32, s1_rs1=64, s1_rs2=64, s1_rs3=64, s1_frm=8, sn_valid=1)
FPU_OUTPUTS = dict(s1_ready=1, sn_ready=1, busy=1, sn_result=64, sn_fflags=5)
# Internal state of the reference datapath, observed through hierarchical
# references in the comparison wrapper (both designs use the same names).
FPU_DEBUG = {
    "state": (7, "state"),
    "computed_direct": (1, "computed.direct"),
    "computed_value": (64, "computed.value"),
    "computed_flags": (5, "computed.flags"),
    "computed_sign": (1, "computed.sign"),
    "computed_magnitude": (256, "computed.magnitude"),
    "computed_scale": (32, "computed.scale"),
    "add_sum": (256, "add_sum"),
    "add_round_scale": (32, "add_round_scale"),
    "mul_accum": (106, "mul_accum"),
    "mul_index": (4, "mul_b_index"),
    "fma_product_mag": (256, "fma_product_mag"),
    "fma_c_mag": (256, "fma_c_mag"),
    "fma_sum": (256, "fma_sum"),
    "fma_round_scale_q": (32, "fma_round_scale_q"),
    "pack_magnitude": (256, "pack_magnitude"),
    "pack_scale": (32, "pack_scale"),
    "pack_exponent": (32, "pack_exponent"),
    "pack_shifted": (256, "pack_shifted"),
    "pack_rounded": (256, "pack_rounded"),
    "pack0_msb_q": (8, "pack0_msb_q"),
    "pack_remaining": (32, "pack_shift_remaining"),
    "pack_guard": (1, "pack_guard"),
    "pack_sticky_q": (1, "pack_sticky_q"),
    "pack_inexact": (1, "pack_inexact"),
    "cvt_magnitude": (256, "cvt_magnitude"),
    "cvt_scale": (32, "cvt_scale"),
    "cvt_integer_mag": (256, "cvt_integer_mag"),
    "cvt_shift": (32, "cvt_shift"),
    "cvt_invalid": (1, "cvt_invalid"),
    "div_spec_q": (1, "div_spec_q"),
    "div_spec_value_q": (64, "div_spec_value_q"),
    "div_spec_flags_q": (5, "div_spec_flags_q"),
    "mul_term_q": (32, "mul_term_q"),
}
ITER_INPUTS = dict(rstn=1, req_valid=1, req_sqrt=1, req_sign=1, req_significand_a=64,
                   req_significand_b=64, req_scale=32, resp_ready=1)
# ``busy`` is kept in the PyMTL module for interface stability; the reference
# generation no longer exports it, so it is not part of the comparison.
ITER_OUTPUTS = dict(req_ready=1, resp_valid=1, resp_sign=1, resp_magnitude=256, resp_scale=32)
ITER_REGS = dict(sqrt_q=1, sign_q=1, scale_q=32, iteration_q=7,
                 div_divisor_q=65, div_remainder_q=65, div_quotient_q=128,
                 sqrt_radicand_q=128, sqrt_remainder_q=130, sqrt_root_q=64)
# Latencies in cycles from the accepting edge to the stored response.
LATENCIES = {
    "add": (21, 31),          # special / aligned add-subtract
    "mul": (21, 86),          # special / 16x16 chunk product pipeline
    "fma": (21, 98),          # special / product, align, segmented sum
    "divsqrt": (22, 87),      # special / 64 iteration core
    "single_cvt": (21,),      # format-format and integer-format conversion
    "int_cvt": (26,),         # float-integer conversion
    "misc": (20,),            # compare, classify, move, min/max, sign
}


def latency_class(inst, fused_opcode):
    op = inst >> 27
    opcode = inst & 0x7F
    if opcode in fused_opcode:
        return "fma"
    if op in (0, 1):
        return "add"
    if op == 2:
        return "mul"
    if op in (3, 11):
        return "divsqrt"
    if op in (8, 26):
        return "single_cvt"
    if op == 24:
        return "int_cvt"
    return "misc"


class Trace:
    def __init__(self, top, path):
        self.top = top
        self.dut = FPU() if top == "FPU" else FPDivSqrt()
        self.inputs = FPU_INPUTS if top == "FPU" else ITER_INPUTS
        self.outputs = FPU_OUTPUTS if top == "FPU" else ITER_OUTPUTS
        self.observed = {name: (width, name) for name, width in self.outputs.items()}
        if top == "FPU":
            for name, (width, signal) in FPU_DEBUG.items():
                self.observed["debug_" + name] = (width, signal)
        for name, width in ITER_REGS.items():
            self.observed["debug_" + name] = (
                width, ("iterative_divsqrt." if top == "FPU" else "") + name)
        self.dut.apply(DefaultPassGroup())
        self.dut.rstn @= 0
        self.dut.sim_tick()
        self.file = path.open("w")
        self.cycles = 0

    def cycle(self, **values):
        values = {name: values.get(name, 1 if name == "rstn" else 0) for name in self.inputs}
        for name, value in values.items():
            getattr(self.dut, name).__imatmul__(value)
        self.dut.sim_eval_combinational()
        # Record the inputs together with the state they produce on the clock
        # edge, matching the comparison driver below.
        self.dut.sim_tick()
        row = list(values.values())
        for width, path in self.observed.values():
            signal = self.dut
            for attr in path.split("."):
                signal = getattr(signal, attr)
            value = int(signal)
            if width <= 64:
                row.append(value)
            else:
                row.extend((value >> bit) & 0xffffffff for bit in range(0, width, 32))
        self.file.write(" ".join(f"{v:x}" for v in row) + "\n")
        self.cycles += 1
        return {name: int(getattr(self.dut, name)) for name in self.outputs}

    def close(self):
        self.file.close()
        print(f"PASS: {self.top} native trace, {self.cycles} cycles", flush=True)


def fpu_trace(trace, vectors, random_cases):
    rng = random.Random(911)
    transactions = 0
    directed = 0
    one = 0x3ff0000000000000
    two = 0x4000000000000000
    fused_opcode = (0x43, 0x47, 0x4b, 0x4f)

    def inst(op, rm=0, rs2=0, d=True):
        return (op << 27) | (int(d) << 25) | (rs2 << 20) | (rm << 12) | 0x53

    def run(instruction, a, b, c=0, frm=0, expected=None, flags=None, latency=None):
        nonlocal transactions, directed
        assert trace.dut.s1_ready
        out = trace.cycle(s1_valid=1, s1_inst=instruction, s1_rs1=a, s1_rs2=b,
                          s1_rs3=c, s1_frm=frm, sn_valid=1)
        age = 1
        consumed = False
        while not out["sn_ready"]:
            consume = rng.randrange(2)
            out = trace.cycle(s1_valid=1, s1_inst=rng.getrandbits(32), s1_rs1=rng.getrandbits(64),
                              s1_rs2=rng.getrandbits(64), s1_rs3=rng.getrandbits(64),
                              s1_frm=rng.randrange(256), sn_valid=consume)
            age += 1
            # While busy the unit must reject new requests, even at the
            # response edge; early consumes must not disturb computation.
            assert out["busy"] and not out["s1_ready"], (hex(instruction), age)
            assert age < 200, "no response"
            consumed = out["sn_ready"] and bool(consume)
        allowed = LATENCIES[latency_class(instruction, fused_opcode)]
        assert age in allowed, (hex(instruction), age, allowed)
        if expected is not None:
            assert (out["sn_result"], out["sn_fflags"]) == (expected, flags), \
                (hex(instruction), hex(a), hex(b), hex(out["sn_result"]), hex(out["sn_fflags"]),
                 hex(expected), flags)
            if latency is not None:
                assert age == latency, (hex(instruction), age, latency)
            directed += 1
        # Backpressured responses must stay stable and the module must stay busy.
        if not consumed:
            # A stalled response must hold its value and the module must stay busy.
            for _ in range(3):
                stalled = trace.cycle(s1_valid=1, s1_inst=rng.getrandbits(32),
                                      s1_rs1=rng.getrandbits(64), sn_valid=0)
                assert stalled == out
        done = trace.cycle(sn_valid=1)
        assert done["s1_ready"] and not done["busy"] and not done["sn_ready"]
        assert done["sn_result"] == out["sn_result"] and done["sn_fflags"] == out["sn_fflags"]
        transactions += 1

    # Directed results, signs, special values and every operation class.
    run(inst(0), one, two, 0, 0, 0x4008000000000000, 0, 31)
    run(inst(1), two, one, 0, 0, one, 0, 31)
    run(inst(1, 2), one, one, 0, 0, 0x8000000000000000, 0, 31)
    run(inst(1, 3), one, one, 0, 0, 0, 0, 31)
    run(inst(0, 2), 0, 0x8000000000000000, 0, 0, 0x8000000000000000, 0, 21)
    run(inst(2), two, two, 0, 0, 0x4010000000000000, 0, 86)
    run(inst(3), one, two, 0, 0, 0x3fe0000000000000, 0, 87)
    run(inst(11), 0x4010000000000000, 0, 0, 0, two, 0, 87)
    run(inst(11), two, 0, 0, 0, 0x3ff6a09e667f3bcd, 1, 87)
    run(inst(3), one, 0, 0, 0, 0x7ff0000000000000, 8, 22)
    run(inst(11), 0xfff8000000000000, 0, 0, 0, 0x7ff8000000000000, 0, 22)
    run(inst(11), 0xbff0000000000000, 0, 0, 0, 0x7ff8000000000000, 16, 22)
    run(inst(11), 0x8000000000000000, 0, 0, 0, 0x8000000000000000, 0, 22)
    run(inst(4), one, 0x8000000000000000, 0, 0, 0xbff0000000000000, 0, 20)
    run(inst(5), one, two, 0, 0, one, 0, 20)
    run(inst(20, 1), one, two, 0, 0, 1, 0, 20)
    run(inst(28, 1), one, 0, 0, 0, 64, 0, 20)
    run(inst(30, 0, 0, False), 0x1234, 0, 0, 0, 0xffffffff00001234, 0, 20)
    run(inst(26), 2, 0, 0, 0, two, 0, 21)
    run(inst(24), two, 0, 0, 0, 2, 0, 26)
    run(inst(8, 0, 0, True), 0xffffffff3f800000, 0, 0, 0, one, 0, 21)
    run(inst(8, 0, 1, False), one, 0, 0, 0, 0xffffffff3f800000, 0, 21)
    for opcode, expected in ((0x43, 0x4014000000000000), (0x47, 0x4008000000000000),
                             (0x4b, 0xc008000000000000), (0x4f, 0xc014000000000000)):
        run((1 << 25) | opcode, two, two, one, 0, expected, 0, 98)
    run(inst(0, 7), one, 0x3ca0000000000000, 0, 3, one + 1, 1, 31)
    run(inst(0, 7), one, 0x3ca0000000000000, 0, 255, one, 1, 31)
    run(inst(3, 0, 0, False), 0xffffffff3f800000, 0xffffffff40000000, 0, 0,
        0xffffffff3f000000, 0, 87)
    print(f"PASS: {directed} directed operations in native PyMTL", flush=True)

    if vectors:
        loaded = 0
        for line in vectors.read_text().splitlines():
            if line.startswith("VECTOR "):
                fields = line.split()
                instruction, a, b, c, frm = (int(v, 16) for v in fields[1:6])
                # The recorded latency belongs to the original single-cycle
                # stage boundaries, so only the architectural result and flags
                # of the supplied vectors are compared.
                run(instruction, a, b, c, frm, int(fields[6], 16), int(fields[7], 16))
                loaded += 1
        assert loaded > 0
        print(f"PASS: {loaded} supplied reference vectors in native PyMTL", flush=True)

    # Special values, subnormals, exponent boundaries, signs, NaN boxing.
    ds = [0, 1, 0xfffffffffffff, 0x10000000000000, 0x3ff0000000000000,
          0x4000000000000000, 0x7fefffffffffffff, 0x7ff0000000000000,
          0x7ff8000000000000, 0x7ff0000000000001]
    ss = [0, 1, 0x7fffff, 0x800000, 0x3f800000, 0x40000000, 0x7f7fffff,
          0x7f800000, 0x7fc00000, 0x7f800001]
    ds += [x | (1 << 63) for x in ds]
    ss = [0xffffffff00000000 | x for x in ss + [x | (1 << 31) for x in ss]] + [0, 0x3f800000]
    operations = (0, 1, 2, 3, 4, 5, 8, 11, 20, 24, 26, 28, 30, 31)
    for d, edges in ((0, ss), (1, ds)):
        for op in operations:
            for rm in range(8):
                for index in range(2):
                    run((op << 27) | (d << 25) | (index << 20) | (rm << 12) | 0x53,
                        rng.choice(edges), rng.choice(edges), rng.choice(edges),
                        rng.choice((0, 1, 2, 3, 4, 5, 7, 255)))
        for opcode in (0x43, 0x47, 0x4b, 0x4f):
            for rm in range(8):
                for _ in range(4):
                    run((d << 25) | (rm << 12) | opcode, rng.choice(edges),
                        rng.choice(edges), rng.choice(edges), rng.randrange(8))
    for i in range(random_cases):
        d = rng.randrange(2)
        op = rng.choice(operations)
        rm = rng.randrange(8)
        opcode = rng.choice((0x43, 0x47, 0x4b, 0x4f)) if i % 4 == 0 else 0x53
        instruction = (op << 27) | (d << 25) | (rng.randrange(4) << 20) | (rm << 12) | opcode
        operands = [rng.getrandbits(64) if d or i % 11 == 0
                    else 0xffffffff00000000 | rng.getrandbits(32) for _ in range(3)]
        run(instruction, *operands, rng.randrange(256))
    # Assert reset in every stage, every iteration, and a stalled response.
    for op in (0, 3, 11):
        for age in range(1, (69 if op in (3, 11) else 5)):
            trace.cycle(s1_valid=1, s1_inst=(op << 27) | 0x02000053,
                        s1_rs1=0x4000000000000000, s1_rs2=0x3ff0000000000000)
            for _ in range(age - 1):
                trace.cycle()
            out = trace.cycle(rstn=0, s1_valid=1, sn_valid=1)
            assert out == dict(s1_ready=1, sn_ready=0, busy=0, sn_result=0, sn_fflags=0)
        run(0x02000053, 0x3ff0000000000000, 0x4000000000000000, 0,
            0, 0x4008000000000000, 0, 31)
    print(f"PASS: {transactions} FPU transactions, stalls and stage resets", flush=True)
    trace.close()


def iterator_trace(trace):
    rng = random.Random(912)
    for sqrt in (0, 1):
        for i in range(120):
            a = (1 << 52) | rng.getrandbits(52)
            b = (1 << 52) | rng.getrandbits(52)
            scale = rng.choice((-2147483648, -1074, -1023, -53, -1, 0, 1, 52, 1023, 2147483647)) \
                if i < 40 else rng.randrange(-2100, 2100)
            sign = rng.randrange(2)
            out = trace.cycle(req_valid=1, req_sqrt=sqrt, req_sign=sign,
                              req_significand_a=a, req_significand_b=b, req_scale=scale & 0xffffffff)
            assert not out["req_ready"] and not out["resp_valid"]
            assert int(trace.dut.iteration_q) == 0
            for step in range(64):
                out = trace.cycle(req_valid=1, req_sqrt=1 - sqrt, req_sign=1 - sign,
                                  req_significand_a=rng.getrandbits(64),
                                  req_significand_b=rng.getrandbits(64),
                                  req_scale=rng.getrandbits(32), resp_ready=rng.randrange(2))
                assert out["resp_valid"] == (step == 63)
                assert int(trace.dut.iteration_q) == step + 1
                assert not out["req_ready"]
            if sqrt:
                radicand = (a << (65 if scale & 1 else 64)) & ((1 << 128) - 1)
                root = math.isqrt(radicand)
                magnitude = root | int(root * root != radicand)
                expected_scale = ((scale - (scale & 1)) // 2 - 32) & 0xffffffff
            else:
                quotient, remainder = divmod(a << 64, b)
                magnitude = quotient | int(remainder != 0)
                expected_scale = (scale - 64) & 0xffffffff
            assert out["resp_magnitude"] == magnitude and out["resp_scale"] == expected_scale
            assert out["resp_sign"] == sign
            for _ in range(3):
                assert trace.cycle(req_valid=1) == out
            out = trace.cycle(resp_ready=1)
            assert out["req_ready"] and not out["resp_valid"]
    trace.close()


def build(output, top, sources, bench, suffix=""):
    directory = output / (top + suffix + "_obj")
    command = ["verilator", "--cc", "--exe", "--build", "-j", "2", "-Wno-WIDTHEXPAND",
               "-Wno-fatal", "--top-module", top, "--Mdir", str(directory)]
    log_path = output / (top + suffix + "-build.log")
    with log_path.open("w") as log:
        result = subprocess.run(command + [str(p) for p in sources] + [str(bench)],
                                stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError(f"Verilator failed; see {log_path}\n{log_path.read_text()[-6000:]}")
    return directory / ("V" + top)


def compare(trace, output, rtl):
    top = "Compare" + trace.top
    ports = ["input logic clk"]
    ports += [f"input logic [{w-1}:0] {n}" for n, w in trace.inputs.items()]
    ports += [f"output logic [{w-1}:0] {prefix}{n}"
              for prefix in ("", "ref_") for n, (w, _) in trace.observed.items()]
    wrapper = f"module {top}(\n" + ",\n".join(ports) + "\n);\n"
    for prefix, instance, module in (("", "dut", trace.top), ("ref_", "reference", trace.top + "Reference")):
        connections = [".clk(clk)"] + [f".{n}({n})" for n in trace.inputs] \
            + [f".{n}({prefix}{n})" for n in trace.outputs]
        wrapper += f"{module} {instance}(" + ",".join(connections) + ");\n"
        for n, (_, path) in trace.observed.items():
            if n not in trace.outputs:
                wrapper += f"assign {prefix}{n} = {instance}.{path};\n"
    wrapper_path = output / (top + ".sv")
    wrapper_path.write_text(wrapper + "endmodule\n")
    reference_paths = []
    for module in (("FPU", "FPDivSqrt") if trace.top == "FPU" else ("FPDivSqrt",)):
        source = (ROOT / f"svsrcnew/{module}.sv").read_text()
        source = source.replace("module " + module + " (", "module " + module + "Reference (")
        source = source.replace("FPDivSqrt iterative_divsqrt", "FPDivSqrtReference iterative_divsqrt")
        path = output / (module + "Reference.sv")
        path.write_text(source)
        reference_paths.append(path)
    columns = len(trace.inputs) + sum(1 if w <= 64 else (w + 31) // 32
                                      for w, _ in trace.observed.values())
    cpp = f'''#include "V{top}.h"
#include <cstdint>
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {{
    if (argc != 2) return 2;
    V{top} dut;
    dut.rstn = 0; dut.clk = 0; dut.eval(); dut.clk = 1; dut.eval();
    std::ifstream input(argv[1]);
    uint64_t v[{columns}]; unsigned cycle = 0;
    while (input >> std::hex >> v[0]) {{
        for (unsigned i=1; i<{columns}; ++i) if (!(input >> std::hex >> v[i])) return 3;
'''
    for i, n in enumerate(trace.inputs):
        cpp += f"        dut.{n} = v[{i}];\n"
    # The trace records the state the applied inputs produce on the clock edge.
    cpp += "        dut.clk = 0; dut.eval(); dut.clk = 1; dut.eval();\n"
    index = len(trace.inputs)
    for n, (width, _) in trace.observed.items():
        for part in range(1 if width <= 64 else (width + 31) // 32):
            accessor = n + (f"[{part}]" if width > 64 else "")
            cpp += f'''        if (dut.{accessor} != v[{index}] || dut.ref_{accessor} != v[{index}]) {{
            std::cerr << "Cycle " << cycle << " {accessor}: native=" << std::hex << v[{index}]
                      << " RTL=" << uint64_t(dut.{accessor}) << " reference=" << uint64_t(dut.ref_{accessor}) << "\\n";
            return 1;
        }}
'''
            index += 1
    cpp += f'''        ++cycle;
    }}
    std::cout << "PASS: {trace.top} native == generated RTL == reference RTL, " << cycle
              << " cycles (outputs, state and pipeline registers)\\n";
    return cycle ? 0 : 4;
}}
'''
    bench = output / (top + ".cpp")
    bench.write_text(cpp)
    binary = build(output, top, [rtl, *reference_paths, wrapper_path], bench)
    subprocess.run([str(binary), str(output / (trace.top + "-cycles.txt"))], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--vectors", type=Path, help="Optional VECTOR file used as extra stimulus")
    parser.add_argument("--random-cases", type=int, default=1200)
    args = parser.parse_args()
    output = (args.output_dir or Path(tempfile.mkdtemp(prefix="pymtl-fpu-"))).resolve()
    output.mkdir(parents=True, exist_ok=True)
    print(f"Artifacts: {output}", flush=True)
    rtl = translate(output)
    trace = Trace("FPU", output / "FPU-cycles.txt")
    fpu_trace(trace, args.vectors, args.random_cases)
    compare(trace, output, rtl)
    rtl_iter = translate(output, "FPDivSqrt")
    trace_iter = Trace("FPDivSqrt", output / "FPDivSqrt-cycles.txt")
    iterator_trace(trace_iter)
    compare(trace_iter, output, rtl_iter)
    binary_reset = build(output, "CompareFPDivSqrt",
                         [rtl_iter, output / "FPDivSqrtReference.sv", output / "CompareFPDivSqrt.sv"],
                         Path(__file__).with_name("test_reset.cpp"), "_reset")
    subprocess.run([str(binary_reset)], check=True)
    print("PASS: all FPU checks", flush=True)


if __name__ == "__main__":
    main()
