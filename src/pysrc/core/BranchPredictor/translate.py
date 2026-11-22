"""Translate the PyMTL branch predictor into a self-contained Verilog file."""

import argparse
import os
from pathlib import Path
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from pymtl3.passes.backends.verilog import VerilogTranslationPass as VTP
from pysrc.core.BranchPredictor import BranchPredictor


def translate(output_dir, enable_dynamic=True):
    output = Path(output_dir).resolve()
    output.mkdir(parents=True, exist_ok=True)
    original_cwd = Path.cwd()
    try:
        os.chdir(output)
        dut = BranchPredictor(enable_dynamic=enable_dynamic)
        dut.elaborate()
        dut.set_metadata(VTP.enable, True)
        dut.set_metadata(VTP.explicit_module_name, "BranchPredictor")
        dut.set_metadata(VTP.explicit_file_name, "BranchPredictor.v")
        dut.apply(VTP())
        path = output / "BranchPredictor.v"
        source = path.read_text()
        # The PyMTL implicit reset is unused. Remove its top-level port while
        # retaining a local tie-off for translated child-free plumbing.
        match = re.search(r"(module BranchPredictor\s*\()(.*?)(\n\);)", source, re.S)
        if match is None:
            raise RuntimeError("Could not find BranchPredictor module interface")
        ports, count = re.subn(r"^  input  logic \[0:0\] reset ,\n", "", match.group(2), flags=re.M)
        if count != 1:
            raise RuntimeError("Unexpected implicit reset interface")
        interface = "module BranchPredictor #(\n    parameter bit ENABLE_DYNAMIC = 1'b1\n) (" + ports + match.group(3)
        source = source[:match.start()] + interface + source[match.end():]
        # The PyMTL elaboration constant maps directly to the reference
        # module parameter so the exported RTL retains both configurations.
        source, count = re.subn(
            r"(localparam logic \[0:0\] __const__enable_dynamic_at_\w+\s*=\s*)[01]'d[01](;)",
            r"\1ENABLE_DYNAMIC\2", source,
        )
        if count != 2:
            raise RuntimeError("Unexpected dynamic-prediction constants")
        # Preserve the reference module's asynchronous low-active reset in RTL.
        source, count = re.subn(r"always_ff @\(posedge clk\) begin : train_and_count", "always_ff @(posedge clk or negedge rstn) begin : train_and_count", source)
        if count != 1:
            raise RuntimeError("Could not adapt branch-predictor reset sensitivity")
        path.write_text(source)
    finally:
        os.chdir(original_cwd)
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", required=True)
    parser.add_argument("--static", action="store_true", help="translate ENABLE_DYNAMIC=0 specialization")
    args = parser.parse_args()
    print(translate(args.output_dir, enable_dynamic=not args.static))
