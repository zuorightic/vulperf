#!/usr/bin/env python3
"""Reject instructions outside the RV64IM subset implemented by the test CPU."""

import re
import subprocess
import sys
from pathlib import Path


ALLOWED = set(
    """
    lui auipc jal jalr beq bne blt bge bltu bgeu
    lb lh lw ld lbu lhu lwu sb sh sw sd
    addi slti sltiu xori ori andi slli srli srai
    add sub sll slt sltu xor srl sra or and
    addiw slliw srliw sraiw addw subw sllw srlw sraw
    fence
    mul mulh mulhsu mulhu div divu rem remu
    mulw divw divuw remw remuw
    """.split()
)


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: check_isa.py OBJDUMP ELF")
    objdump, elf = sys.argv[1], Path(sys.argv[2])
    output = subprocess.check_output(
        [objdump, "-d", "-M", "no-aliases,numeric", str(elf)], text=True
    )
    instruction = re.compile(r"^\s*[0-9a-f]+:\s+([0-9a-f]+)\s+([a-z][a-z0-9.]*)\b")
    bad = []
    count = 0
    for line in output.splitlines():
        match = instruction.match(line)
        if not match:
            continue
        encoding, mnemonic = match.groups()
        count += 1
        if len(encoding) != 8 or mnemonic not in ALLOWED:
            bad.append((mnemonic, line.strip()))
    if count == 0:
        raise SystemExit("ISA check failed: no instructions found")
    if bad:
        print("ISA check failed; non-RV64IM or compressed instructions found:")
        for mnemonic, line in bad:
            print(f"  {mnemonic}: {line}")
        raise SystemExit(1)
    print(f"ISA check passed: {count} instructions, all 32-bit RV64IM")


if __name__ == "__main__":
    main()

