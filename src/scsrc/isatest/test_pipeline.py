#!/usr/bin/env python3
"""Directed SystemC pipeline tests: control flow, predictor training, flush,
forwarding and error context, with exact cycle counts.

Mirrors svsrc/isatest/test_pipeline.py, but drives the SystemC driver built from
scsrc/isatest/main.cpp, and additionally cross-checks every directed case
against the Verilator SystemVerilog core when that build is available.
"""
from types import SimpleNamespace

from run import ROOT, simulate

REFERENCE = ROOT / "svsrc/isatest/obj_dir/VCore"


def addi(rd, rs1, imm):
    return ((imm & 4095) << 20) | (rs1 << 15) | (rd << 7) | 0x13


def branch(rs1, rs2, funct3, offset):
    v = offset & 8191
    return (((v >> 12) << 31) | (((v >> 5) & 63) << 25) | (rs2 << 20) |
            (rs1 << 15) | (funct3 << 12) | (((v >> 1) & 15) << 8) | (((v >> 11) & 1) << 7) | 0x63)


def jal(rd, offset):
    v = offset & 0x1FFFFF
    return ((((v >> 20) & 1) << 31) | (((v >> 1) & 0x3FF) << 21) | (((v >> 11) & 1) << 20) |
            (((v >> 12) & 0xFF) << 12) | (rd << 7) | 0x6F)


def main():
    reference = str(REFERENCE) if REFERENCE.exists() else None
    for wait in (0, 1, 3, 7):
        args = SimpleNamespace(max_cycles=20000, memory_wait=wait, compare_core=reference)
        # Loop with a taken branch: BTB/BHT training, mispredictions and flushes.
        case = {"instructions": [addi(1, 0, 10), addi(2, 0, 0), addi(2, 2, 1), addi(1, 1, -1),
                                 branch(1, 0, 1, -8), addi(3, 2, 1)],
                "expected_instret": 33, "expected_registers": {"x0": 0, "x1": 0, "x2": 10, "x3": 11}}
        state = simulate(case, args)
        assert (state["predictions"], state["mispredictions"], state["btb_hits"]) == (10, 3, 9), state
        assert state["cycles"] == 43, state
        # Two younger instructions, including a store, must be killed on redirect.
        case = {"instructions": [addi(1, 0, 256), addi(2, 0, 7), branch(2, 2, 0, 12),
                                 0x0020b023, addi(3, 0, 99), addi(3, 0, 3)],
                "expected_instret": 4, "expected_registers": {"x3": 3},
                "expected_memory": {str(256 + i): 0 for i in range(8)}}
        simulate(case, args)
        # JAL with a negative offset plus a conditional loop exit. A backward
        # JAL exercises the sign extension of the 21-bit jump immediate, whose
        # bit 20 is ins[31]; a forward-only JAL never touches that bit.
        #   0x00 addi x1, x0, 3      0x08 jal  x0, +8      0x10 addi x2, x2, 1
        #   0x04 addi x2, x0, 0      0x0c addi x2, x0, 99  0x14 addi x1, x1, -1
        #   0x18 beq  x1, x0, +8     0x1c jal  x5, -12     0x20 addi x4, x0, 7
        case = {"instructions": [addi(1, 0, 3), addi(2, 0, 0), jal(0, 8), addi(2, 0, 99),
                                 addi(2, 2, 1), addi(1, 1, -1), branch(1, 0, 0, 8), jal(5, -12),
                                 addi(4, 0, 7)],
                "expected_instret": 15,
                "expected_registers": {"x1": 0, "x2": 3, "x4": 7, "x5": 0x20}}
        state = simulate(case, args)
        # Load a base, stall the next memory operation while its producer
        # retires, then consume that base. Exercises saved WB bypass values.
        case = {"instructions": [addi(1, 0, 256), 0x0000b103, 0x0080b183, 0x00310233],
                "expected_instret": 4, "initial_memory": {"256": 7, "264": 9},
                "expected_registers": {"x1": 256, "x2": 7, "x3": 9, "x4": 16}}
        simulate(case, args)
        for instruction, code, value in ((0xffffffff, 1, 0xffffffff),
                                         (0x00103083, 3, 1), (0x000030a3, 4, 1),
                                         (0x002000ef, 2, 2)):
            simulate({"instructions": [instruction], "expected_instret": 10,
                      "expected_error": {"code": code, "pc": 0, "inst": instruction,
                                         "value": value}}, args)
        invalid_rm = (2 << 20) | (5 << 15) | (5 << 12) | 0x73  # csrrwi x0, frm, 5
        fadd_dyn = (1 << 25) | (7 << 12) | 0x53
        simulate({"instructions": [invalid_rm, fadd_dyn], "expected_instret": 10,
                  "expected_error": {"code": 1, "pc": 4, "inst": fadd_dyn, "value": fadd_dyn}},
                 args)
        print(f"SystemC pipeline training/flush/forwarding/error checks PASS "
              f"(memory wait={wait}"
              f"{', cross-checked against the SV core' if reference else ''})")


if __name__ == "__main__":
    main()
