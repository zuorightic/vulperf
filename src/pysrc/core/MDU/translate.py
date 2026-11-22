"""Run directly to generate MDU.v in the requested output directory."""
import argparse
import os
import re
from pathlib import Path

from pymtl3.passes.backends.verilog import VerilogTranslationPass
from MDU import MDU


def translate(output):
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    previous = Path.cwd()
    try:
        os.chdir(output)
        dut = MDU()
        dut.elaborate()
        dut.set_metadata(VerilogTranslationPass.enable, True)
        dut.set_metadata(VerilogTranslationPass.explicit_module_name, "MDU")
        dut.set_metadata(VerilogTranslationPass.explicit_file_name, "MDU.v")
        dut.apply(VerilogTranslationPass())
        # PyMTL always exports its implicit reset port. It is unused here;
        # remove only that declaration, with a guard against any actual use.
        # The entire datapath and state machine come from the translator.
        path = output / "MDU.v"
        source = path.read_text()
        source, count = re.subn(r"^  input  logic \[0:0\] reset ,\n", "", source, flags=re.M)
        if count != 1 or re.search(r"\breset\b", source):
            raise RuntimeError("Cannot safely remove PyMTL's implicit reset port")
        path.write_text(source)
    finally:
        os.chdir(previous)
    return output / "MDU.v"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", required=True)
    print(translate(parser.parse_args().output_dir))
