"""Native PyMTL arithmetic checks plus a cycle-by-cycle comparison against RTL.

Run: python3 pysrc/core/MDU/test_mdu.py [--output-dir /tmp/mdu-test]

The reference is ``svsrcnew/MDU.sv``, the backend-tuned generation of the
microarchitecture implemented by ``MDU.py``.  The trace drives identical
stimulus into the translated PyMTL RTL and the reference RTL and compares every
externally visible output plus the internal pipeline state (product,
accumulator, divider registers, indices) after every clock edge.  Requires
PyMTL3, Verilator and a C++ compiler; build artifacts stay outside the repo.
"""
import argparse
from pathlib import Path
import random
import subprocess
import tempfile

from pymtl3 import DefaultPassGroup
from MDU import MDU
from translate import translate


MASK = (1 << 64) - 1
INPUTS = ("rstn", "s1_valid", "s1_op", "s1_word", "s1_lhs", "s1_rhs", "sn_valid")
OUTPUTS = ("s1_ready", "sn_ready", "sn_result", "busy")
# Internal state, observed through hierarchical references in the wrapper.
DEBUG = {
    "state": (4, "state"),
    "op_q": (4, "op_q"),
    "word_q": (1, "word_q"),
    "multiply": (1, "multiply"),
    "negative_q": (1, "negative_q"),
    "dividend_negative_q": (1, "dividend_negative_q"),
    "zero_q": (1, "zero_q"),
    "groups": (6, "groups"),
    "lhs_mag": (64, "lhs_mag"),
    "rhs_mag": (64, "rhs_mag"),
    "original": (64, "original"),
    "mul_a_index": (2, "mul_a_index"),
    "mul_b_index": (2, "mul_b_index"),
    "mul_term_q": (32, "mul_term_q"),
    "mul_partial_q": (128, "mul_partial_q"),
    "product": (128, "product"),
    "selected": (64, "selected"),
    "div_dividend": (64, "div_work.dividend"),
    "div_divisor": (65, "div_work.divisor"),
    "div_remainder": (65, "div_work.remainder"),
    "div_quotient": (64, "div_work.quotient"),
}
# Latency measured from the accepting edge to the stored response, matching the
# reference's MUL_TERM/MUL_SHIFT/MUL_ACC and one-bit-per-cycle division.
LATENCY_MUL = 52
LATENCY_DIV = 68


def expected(op, word, lhs, rhs):
    width = 32 if word else 64
    mask = (1 << width) - 1
    a, b = lhs & mask, rhs & mask
    def signed(x):
        return x - (1 << width) if x >> (width - 1) else x
    if 1 <= op <= 4:
        x = signed(a) if not word and op in (2, 3) else a
        y = signed(b) if not word and op == 2 else b
        result = x * y
        if not word and op != 1:
            result >>= 64
    else:
        x, y = (signed(a), signed(b)) if op in (5, 7) else (a, b)
        if y == 0:
            result = a if op in (7, 8) else MASK
        else:
            q = abs(x) // abs(y)
            if (x < 0) != (y < 0):
                q = -q
            result = x - q * y if op in (7, 8) else q
    if word:
        result &= 0xffffffff
        if result & 0x80000000:
            result -= 1 << 32
    return result & MASK


def remaining_expected(op, age):
    """Cycles left until the stored response, saturating at the 6-bit width."""
    latency = LATENCY_MUL if 1 <= op <= 4 else LATENCY_DIV
    return min(latency - age, 63)


def make_trace(path):
    rng = random.Random(911)
    dut = MDU()
    dut.apply(DefaultPassGroup())
    dut.rstn @= 0
    dut.sim_tick()  # Establish identical reset state before tracing.
    count = 0
    transactions = 0
    last_remaining = 0
    with path.open("w") as trace:
        def cycle(rstn=1, valid=0, op=0, word=0, lhs=0, rhs=0, consume=0):
            nonlocal count, last_remaining
            values = (rstn, valid, op, word, lhs, rhs, consume)
            for name, value in zip(INPUTS, values):
                getattr(dut, name).__imatmul__(value)
            dut.sim_eval_combinational()
            outputs = tuple(int(getattr(dut, name)) for name in OUTPUTS)
            last_remaining = int(dut.remaining)
            row = list(values) + list(outputs)
            for width, name in DEBUG.values():
                signal = dut
                for attr in name.split("."):
                    signal = getattr(signal, attr)
                value = int(signal)
                row.extend([value] if width <= 64 else
                           [(value >> bit) & 0xffffffff for bit in range(0, width, 32)])
            trace.write(" ".join(f"{v:x}" for v in row) + "\n")
            count += 1
            dut.sim_tick()
            return outputs

        def run(op, word, a, b):
            nonlocal transactions
            latency = LATENCY_MUL if 1 <= op <= 4 else LATENCY_DIV
            assert cycle(valid=1, op=op, word=word, lhs=a, rhs=b, consume=1)[0] == 1
            for age in range(latency):
                # Early consume and new requests must not interrupt computation.
                out = cycle(valid=1, op=rng.randrange(16), word=rng.randrange(2),
                            lhs=rng.getrandbits(64), rhs=rng.getrandbits(64),
                            consume=0 if age == latency - 1 else rng.randrange(2))
                assert (out[0], out[1], out[3]) == (0, int(age == latency - 1), 1)
                assert last_remaining == remaining_expected(op, age), (op, age, last_remaining)
            result = expected(op, word, a, b)
            assert out[2] == result, (op, word, hex(a), hex(b), hex(out[2]), hex(result))
            for _ in range(rng.randrange(5)):
                stalled = cycle(valid=1, op=rng.randrange(16), lhs=rng.getrandbits(64),
                                rhs=rng.getrandbits(64), consume=0)
                assert stalled == (0, 1, result, 1)
                assert last_remaining == 1
            assert cycle(valid=1, op=1, lhs=123, rhs=456, consume=1) == (0, 1, result, 1, )
            out = cycle()
            assert (out[0], out[1], out[3]) == (1, 0, 0)
            assert last_remaining == 0
            transactions += 1

        edges = (0, 1, 2, 0x7fffffff, 0x80000000, 0xffffffff,
                 0x100000000, 0x7fffffffffffffff, 0x8000000000000000, MASK)
        # Includes all 4-bit encodings, including the reference's fallbacks,
        # and W forms of high multiplication even though RV64M does not use them.
        for op in range(16):
            for word in range(2):
                for a in edges:
                    for b in edges:
                        run(op, word, a, b)
                for _ in range(15):
                    run(op, word, rng.getrandbits(64), rng.getrandbits(64))
        # Reset at every multiply/divide stage, including stalled output.
        for op in (1, 5):
            for age in range((LATENCY_MUL if op == 1 else LATENCY_DIV) + 3):
                cycle(valid=1, op=op, lhs=MASK, rhs=7)
                for _ in range(age):
                    cycle()
                cycle(rstn=0, valid=1, consume=1)
                out = cycle()
                assert (out[0], out[1], out[3]) == (1, 0, 0)
                assert last_remaining == 0
                run(1, 0, 7, 9)
    print(f"PASS: native PyMTL, {transactions} transactions, {count} cycles", flush=True)
    return count


def build_and_run(output):
    repo = Path(__file__).resolve().parents[3]
    rtl = translate(output)
    trace = output / "cycles.txt"
    make_trace(trace)
    # Instantiate both designs with identical stimuli and expose every output
    # plus the internal state of both pipelines.
    reference = output / "MDUReference.sv"
    reference.write_text((repo / "svsrcnew/MDU.sv").read_text()
                         .replace("module MDU (", "module MDUReference (", 1))
    widths = {"s1_op": 4, "s1_lhs": 64, "s1_rhs": 64, "sn_result": 64}
    ports = ["input logic clk"]
    ports += [f"input logic [{widths.get(n, 1)-1}:0] {n}" for n in INPUTS]
    ports += [f"output logic [{widths.get(n, 1)-1}:0] {prefix}{n}"
              for prefix in ("", "ref_") for n in OUTPUTS]
    ports += [f"output logic [{width-1}:0] {prefix}debug_{n}"
              for prefix in ("", "ref_") for n, (width, _) in DEBUG.items()]
    wrapper = "module Compare(\n" + ",\n".join(ports) + "\n);\n"
    for module, instance, prefix in (("MDU", "dut", ""), ("MDUReference", "reference", "ref_")):
        connections = [".clk(clk)"] + [f".{n}({n})" for n in INPUTS] \
            + [f".{n}({prefix}{n})" for n in OUTPUTS]
        wrapper += f"{module} {instance} (" + ",".join(connections) + ");\n"
        for name, (_, path) in DEBUG.items():
            wrapper += f"assign {prefix}debug_{name} = {instance}.{path};\n"
    (output / "Compare.sv").write_text(wrapper + "endmodule\n")

    columns = [f"{n}" for n in INPUTS]
    for prefix in ("", "ref_"):
        for name, (width, _) in DEBUG.items():
            for part in range(1 if width <= 64 else (width + 31) // 32):
                columns.append(f"{prefix}debug_{name}" + (f"[{part}]" if width > 64 else ""))
    column_count = len(INPUTS) + len(OUTPUTS) \
        + sum(1 if w <= 64 else (w + 31) // 32 for w, _ in DEBUG.values())
    cpp = '''#include "VCompare.h"
#include <cstdint>
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    VCompare dut;
    dut.rstn = 0; dut.clk = 0; dut.eval();
    dut.clk = 1; dut.eval();
    std::ifstream input(argv[1]);
    uint64_t v[%d]; unsigned cycle = 0;
    while (input >> std::hex >> v[0]) {
        for (unsigned i=1; i<%d; ++i) if (!(input >> std::hex >> v[i])) return 3;
''' % (column_count, column_count)
    for i, name in enumerate(INPUTS):
        cpp += f"        dut.{name} = v[{i}];\n"
    cpp += "        dut.clk = 0; dut.eval();\n"
    for i, name in enumerate(OUTPUTS, len(INPUTS)):
        cpp += f'''        if (dut.{name} != v[{i}] || dut.ref_{name} != v[{i}]) {{
            std::cerr << "Mismatch at cycle " << cycle << " {name}: PyMTL=" << v[{i}]
                      << " generated=" << uint64_t(dut.{name}) << " reference=" << uint64_t(dut.ref_{name}) << "\\n";
            return 1;
        }}
'''
    index = len(INPUTS) + len(OUTPUTS)
    for name, (width, _) in DEBUG.items():
        parts = [""] if width <= 64 else [f"[{part}]" for part in range((width + 31) // 32)]
        for part in parts:
            cpp += f'''        if (dut.debug_{name}{part} != v[{index}] || dut.ref_debug_{name}{part} != v[{index}]) {{
            std::cerr << "Mismatch at cycle " << cycle << " debug_{name}{part}: PyMTL=" << v[{index}]
                      << " generated=" << uint64_t(dut.debug_{name}{part})
                      << " reference=" << uint64_t(dut.ref_debug_{name}{part}) << "\\n";
            return 1;
        }}
'''
            index += 1
    cpp += '''        dut.clk = 1; dut.eval(); ++cycle;
    }
    std::cout << "PASS: native PyMTL == generated RTL == svsrcnew/MDU.sv, " << cycle
              << " cycles (outputs + internal pipeline state)\\n";
    return cycle ? 0 : 4;
}
'''
    bench = output / "compare.cpp"
    bench.write_text(cpp)

    def build(top, sources, bench, directory):
        # PyMTL 3.1.17 emits a narrow constant initializing its integer loop
        # index. Suppress only that translator width diagnostic.
        command = ["verilator", "--cc", "--exe", "--build", "-j", "2", "-Wno-WIDTHEXPAND",
                   "-Wno-fatal", "--top-module", top, "--Mdir", str(directory)]
        with (output / f"{top}-build.log").open("w") as log:
            subprocess.run(command + [str(p) for p in sources] + [str(bench)],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        return directory / f"V{top}"
    binary = build("Compare", [rtl, reference, output / "Compare.sv"], bench, output / "compare_obj")
    subprocess.run([str(binary), str(trace)], check=True)
    print(f"PASS: all checks; artifacts: {output}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path)
    args = parser.parse_args()
    output = args.output_dir or Path(tempfile.mkdtemp(prefix="pymtl-mdu-"))
    build_and_run(output.resolve())
