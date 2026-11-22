"""Native, generated, and reference RTL checks for the branch predictor."""

import argparse
from pathlib import Path
import random
import subprocess
import sys
import tempfile

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from pymtl3 import DefaultPassGroup
from pysrc.core.BranchPredictor import BranchPredictor
from pysrc.core.BranchPredictor.translate import translate


ROOT = Path(__file__).resolve().parents[3]
INPUTS = ("rstn", "predict_pc", "update_valid", "update_pc", "update_target",
          "update_actual_next_pc", "update_predicted_next_pc", "update_predicted_hit",
          "update_conditional", "update_taken")
OUTPUTS = ("predicted_next_pc", "predicted_hit", "predicted_taken", "prediction_count",
           "misprediction_count", "btb_hit_count")


class NativeTrace:
    def __init__(self, enabled, path):
        self.dut = BranchPredictor(enable_dynamic=enabled)
        self.dut.apply(DefaultPassGroup())
        self.dut.rstn @= 0
        self.dut.sim_tick()
        self.path = path
        self.file = path.open("w")
        self.cycles = 0

    def cycle(self, **signals):
        defaults = dict(rstn=1, predict_pc=0, update_valid=0, update_pc=0, update_target=0,
                        update_actual_next_pc=0, update_predicted_next_pc=0, update_predicted_hit=0,
                        update_conditional=0, update_taken=0)
        defaults.update(signals)
        for name, value in defaults.items():
            getattr(self.dut, name).__imatmul__(value)
        self.dut.sim_tick()
        result = tuple(int(getattr(self.dut, name)) for name in OUTPUTS)
        self.file.write(" ".join(f"{value:x}" for value in (*defaults.values(), *result)) + "\n")
        self.cycles += 1
        return result

    def close(self):
        self.file.close()


def run_native(enabled, path, random_updates):
    t = NativeTrace(enabled, path)
    def predict(pc):
        return t.cycle(predict_pc=pc)
    def update(pc, target, actual, predicted, hit, conditional, taken):
        return t.cycle(predict_pc=pc, update_valid=1, update_pc=pc, update_target=target,
                       update_actual_next_pc=actual, update_predicted_next_pc=predicted,
                       update_predicted_hit=hit, update_conditional=conditional, update_taken=taken)
    pc, target = 0x1000, 0x9000
    assert predict(pc)[:3] == (pc + 4, 0, 0)
    update(pc, target, target, pc + 4, 0, 1, 1)
    first = predict(pc)
    if enabled:
        assert first[:3] == (pc + 4, 1, 0)  # weakly not taken after allocation
        update(pc, target, target, pc + 4, 1, 1, 1)
        assert predict(pc)[:3] == (target, 1, 1)
        update(pc, target + 8, pc + 4, target, 1, 1, 0)
        assert predict(pc)[:3] == (pc + 4, 1, 0)
        # A direct-mapped collision changes tag/target and reinitializes counter.
        collide = pc ^ (1 << 8)
        update(collide, target + 0x100, target + 0x100, collide + 4, 0, 0, 1)
        assert predict(pc)[:3] == (pc + 4, 0, 0)
        assert predict(collide)[:3] == (target + 0x100, 1, 1)
    else:
        assert first[:3] == (pc + 4, 0, 0)
    rng = random.Random(911 if enabled else 912)
    for _ in range(random_updates):
        update_pc = (rng.getrandbits(62) << 2)
        actual = rng.getrandbits(64)
        predicted = rng.getrandbits(64)
        t.cycle(predict_pc=rng.getrandbits(62) << 2, update_valid=1, update_pc=update_pc,
                update_target=rng.getrandbits(64), update_actual_next_pc=actual,
                update_predicted_next_pc=predicted, update_predicted_hit=rng.randrange(2),
                update_conditional=rng.randrange(2), update_taken=rng.randrange(2))
        for _ in range(2):
            t.cycle(predict_pc=rng.getrandbits(62) << 2)
    counts = tuple(int(getattr(t.dut, name)) for name in OUTPUTS[3:])
    assert counts[0] == random_updates + (4 if enabled else 1)
    t.close()
    print(f"PASS: native {'dynamic' if enabled else 'static'} predictor, {t.cycles} cycles", flush=True)
    return t


def compare(trace, output, rtl, enabled):
    reference = output / "BranchPredictorReference.sv"
    source = (ROOT / "svsrc/core/BranchPredictor.sv").read_text()
    reference.write_text(source.replace("module BranchPredictor #(", "module BranchPredictorReference #(", 1))
    port_lines = ["input logic clk"]
    widths = {name: 64 for name in INPUTS + OUTPUTS}
    widths.update({"rstn": 1, "update_valid": 1, "update_predicted_hit": 1,
                   "update_conditional": 1, "update_taken": 1, "predicted_hit": 1, "predicted_taken": 1})
    port_lines += [f"input logic [{widths[name]-1}:0] {name}" for name in INPUTS]
    port_lines += [f"output logic [{widths[name]-1}:0] {prefix}{name}" for prefix in ("", "ref_") for name in OUTPUTS]
    wrapper = "module CompareBranchPredictor #(parameter bit ENABLE_DYNAMIC=1'b1) (\n" + ",\n".join(port_lines) + "\n);\n"
    dut_conn = ",".join([".clk(clk)"] + [f".{name}({name})" for name in INPUTS] + [f".{name}({name})" for name in OUTPUTS])
    wrapper += f"BranchPredictor #(.ENABLE_DYNAMIC(ENABLE_DYNAMIC)) dut({dut_conn});\n"
    ref_conn = ",".join([".clk(clk)"] + [f".{name}({name})" for name in INPUTS] + [f".{name}(ref_{name})" for name in OUTPUTS])
    wrapper += f"BranchPredictorReference #(.ENABLE_DYNAMIC(ENABLE_DYNAMIC)) reference({ref_conn});\nendmodule\n"
    wrapper_path = output / "CompareBranchPredictor.sv"
    wrapper_path.write_text(wrapper)
    cpp = '''#include "VCompareBranchPredictor.h"
#include <cstdint>
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  VCompareBranchPredictor dut;
  dut.rstn=0; dut.clk=0; dut.eval(); dut.clk=1; dut.eval();
  std::ifstream in(argv[1]); uint64_t v[16]; unsigned cycle=0;
  while (in >> std::hex >> v[0]) {
    for (unsigned i=1;i<16;++i) if (!(in >> std::hex >> v[i])) return 3;
'''
    for i, name in enumerate(INPUTS):
        cpp += f"    dut.{name}=v[{i}];\n"
    cpp += "    dut.clk=0; dut.eval(); dut.clk=1; dut.eval();\n"
    for i, name in enumerate(OUTPUTS, len(INPUTS)):
        cpp += f'''    if (dut.{name} != v[{i}] || dut.ref_{name} != v[{i}]) {{
      std::cerr << "cycle " << cycle << " {name} native=" << std::hex << v[{i}]
                << " generated=" << uint64_t(dut.{name}) << " reference=" << uint64_t(dut.ref_{name}) << "\\n";
      return 1;
    }}
'''
    cpp += '    ++cycle;\n  }\n  std::cout << "PASS: native == generated RTL == reference RTL, " << cycle << " cycles\\n";\n  return cycle ? 0 : 4;\n}\n'
    bench = output / "compare.cpp"
    bench.write_text(cpp)
    obj = output / ("static_obj" if not enabled else "dynamic_obj")
    command = ["verilator", "--cc", "--exe", "--build", "-j", "2", "-Wno-WIDTHEXPAND", "--top-module", "CompareBranchPredictor", "--Mdir", str(obj)]
    if not enabled:
        command.append("-GENABLE_DYNAMIC=0")
    with (output / ("static-build.log" if not enabled else "dynamic-build.log")).open("w") as log:
        subprocess.run(command + [str(rtl), str(reference), str(wrapper_path), str(bench)], stdout=log, stderr=subprocess.STDOUT, check=True)
    subprocess.run([str(obj / "VCompareBranchPredictor"), str(trace.path)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--random-updates", type=int, default=2000)
    args = parser.parse_args()
    output = (args.output_dir or Path(tempfile.mkdtemp(prefix="pymtl-bp-"))).resolve()
    output.mkdir(parents=True, exist_ok=True)
    rtl = translate(output)
    for enabled in (True, False):
        trace = run_native(enabled, output / ("dynamic.trace" if enabled else "static.trace"), args.random_updates)
        compare(trace, output, rtl, enabled)
    # The native PyMTL reset is sampled at a clock edge. The exported RTL
    # retains the original module's asynchronous assertion; compare it here.
    reset_obj = output / "reset_obj"
    reset_command = ["verilator", "--cc", "--exe", "--build", "-j", "2", "-Wno-WIDTHEXPAND",
                     "--top-module", "CompareBranchPredictor", "--Mdir", str(reset_obj)]
    with (output / "reset-build.log").open("w") as log:
        subprocess.run(reset_command + [str(rtl), str(output / "BranchPredictorReference.sv"),
                        str(output / "CompareBranchPredictor.sv"), str(Path(__file__).with_name("test_reset.cpp"))],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    subprocess.run([str(reset_obj / "VCompareBranchPredictor")], check=True)
    print(f"PASS: all checks; artifacts: {output}")


if __name__ == "__main__":
    main()
