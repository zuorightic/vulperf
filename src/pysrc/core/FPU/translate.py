"""Generate synthesizable SystemVerilog; adapt only reset/interface declarations."""
import argparse
import os
from pathlib import Path
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from pysrc.core.FPU import FPU, FPDivSqrt
from pymtl3.passes.backends.verilog import VerilogTranslationPass as VTP


def translate(output, top="FPU"):
    if top not in ("FPU", "FPDivSqrt"):
        raise ValueError(f"Unsupported top: {top}")
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    previous = Path.cwd()
    try:
        os.chdir(output)
        dut = FPU() if top == "FPU" else FPDivSqrt()
        dut.elaborate()
        dut.set_metadata(VTP.enable, True)
        dut.set_metadata(VTP.explicit_module_name, top)
        dut.set_metadata(VTP.explicit_file_name, top + ".v")
        child = dut.iterative_divsqrt if top == "FPU" else dut
        child.set_metadata(VTP.explicit_module_name, "FPDivSqrt")
        dut.apply(VTP())
        path = output / (top + ".v")
        source = path.read_text()
        # Reject any future use of the implicit reset in actual logic before
        # tying it off. Only declarations and hierarchy plumbing are allowed.
        for line in source.splitlines():
            code = line.split("//", 1)[0].strip()
            if re.search(r"\breset\b", code) and not (
                re.fullmatch(r"input\s+logic\s+\[0:0\]\s+reset\s*,?", code)
                or re.fullmatch(r"\.reset\(\s*\w+\s*\)\s*,?", code)
                or re.fullmatch(r"assign\s+\w+__reset\s*=\s*reset;", code)
            ):
                raise RuntimeError(f"Implicit reset is used in logic: {code}")
        # PyMTL's implicit active-high reset is unused by all arithmetic/state
        # blocks. Keep the internal hierarchy connection tied low, not a port.
        pattern = rf"(module {top}\s*\()(.*?)(\n\);)"
        def interface(match):
            ports, count = re.subn(r"^  input  logic \[0:0\] reset ,\n", "", match[2], flags=re.M)
            if count != 1:
                raise RuntimeError("Unexpected implicit reset declaration")
            return match[1] + ports + match[3] + "\n  wire reset = 1'b0;\n"
        source, count = re.subn(pattern, interface, source, flags=re.S)
        if count != 1:
            raise RuntimeError("Top module declaration not found")
        # update_ff has only posedge semantics. Preserve the reference child's
        # asynchronous assertion in exported hardware; reset values/branches
        # remain entirely generated from PyMTL. Top-level FPU stays synchronous.
        def child_reset(match):
            if not re.search(r"always_ff @\(posedge clk\) begin : registers\s+if \( ~rstn \) begin", match[0]):
                raise RuntimeError("Unexpected FPDivSqrt reset branch")
            body, count = re.subn(r"always_ff @\(posedge clk\)", "always_ff @(posedge clk or negedge rstn)", match[0])
            if count != 1:
                raise RuntimeError("Expected exactly one FPDivSqrt register block")
            body = re.sub(r"logic \[31:0\] (req_scale|resp_scale)", r"logic signed [31:0] \1", body)
            return body
        source, count = re.subn(r"module FPDivSqrt\s*\(.*?endmodule", child_reset, source, flags=re.S)
        if count != 1:
            raise RuntimeError("FPDivSqrt module not found")
        path.write_text(source)
    finally:
        os.chdir(previous)
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", required=True)
    parser.add_argument("--top", choices=("FPU", "FPDivSqrt"), default="FPU")
    args = parser.parse_args()
    print(translate(args.output_dir, args.top))
