"""Generate synthesizable SystemVerilog; adapt only reset/interface declarations."""
import argparse
import os
from pathlib import Path
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from pymtl3.passes.backends.verilog import VerilogTranslationPass as VTP
from pysrc.core.Core import Core


def adapt_child_resets(source):
    """Restore the reference child modules' asynchronous low-active resets.

    PyMTL ``update_ff`` is clock-edge based; the reference BranchPredictor and
    FPDivSqrt assert their reset on the falling edge of ``rstn``. Only the
    sensitivity list is adapted here (the FPU translate script does the same).
    """
    source, count = re.subn(r"always_ff @\(posedge clk\) begin : train_and_count",
                            "always_ff @(posedge clk or negedge rstn) begin : train_and_count",
                            source)
    if count != 1:
        raise RuntimeError("Could not adapt the BranchPredictor reset sensitivity")
    source, count = re.subn(
        r"module FPDivSqrt\w*\s*\(.*?endmodule",
        _fpdivsqrt_reset, source, flags=re.S)
    if count != 1:
        raise RuntimeError("FPDivSqrt module not found")
    return source


def _fpdivsqrt_reset(match):
    body, count = re.subn(r"always_ff @\(posedge clk\)",
                          "always_ff @(posedge clk or negedge rstn)", match.group(0))
    if count != 1:
        raise RuntimeError("Unexpected FPDivSqrt register block")
    body = re.sub(r"logic \[31:0\] (req_scale|resp_scale)",
                  r"logic signed [31:0] \1", body)
    return body


def translate(output, reset_pc=0):
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    previous = Path.cwd()
    try:
        os.chdir(output)
        dut = Core(reset_pc=reset_pc)
        dut.elaborate()
        dut.set_metadata(VTP.enable, True)
        dut.set_metadata(VTP.explicit_module_name, "Core")
        dut.set_metadata(VTP.explicit_file_name, "Core.v")
        dut.apply(VTP())
        path = output / "Core.v"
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
        # PyMTL's implicit active-high reset is unused; keep child plumbing and
        # remove only the top-level port.
        pattern = r"(module Core\s*\()(.*?)(\n\);)"
        def interface(match):
            ports, count = re.subn(r"^  input  logic \[0:0\] reset ,\n",
                                   "", match.group(2), flags=re.M)
            if count != 1:
                raise RuntimeError("Unexpected implicit reset declaration")
            return match.group(1) + ports + match.group(3) + "\n  wire reset = 1'b0;\n"
        source, count = re.subn(pattern, interface, source, flags=re.S)
        if count != 1:
            raise RuntimeError("Top module declaration not found")
        source = adapt_child_resets(source)
        path.write_text(source)
    finally:
        os.chdir(previous)
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", required=True)
    parser.add_argument("--reset-pc", type=lambda v: int(v, 0), default=0)
    print(translate(parser.parse_args().output_dir, parser.parse_args().reset_pc))
