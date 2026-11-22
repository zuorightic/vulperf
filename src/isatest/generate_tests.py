#!/usr/bin/env python3

import json
import struct
from pathlib import Path


MASK64 = (1 << 64) - 1
OUT = Path(__file__).resolve().parent

for old_test in OUT.glob("*.json"):
    old_test.unlink()


def u64(value):
    return value & MASK64


def i_type(imm, rs1, funct3, rd, opcode=0x13):
    return ((imm & 0xFFF) << 20) | (rs1 << 15) | (funct3 << 12) | (rd << 7) | opcode


def r_type(funct7, rs2, rs1, funct3, rd, opcode=0x33):
    return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | (rd << 7) | opcode


def s_type(imm, rs2, rs1, funct3):
    imm &= 0xFFF
    return ((imm >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | ((imm & 0x1F) << 7) | 0x23


def fp_r(funct7, rs2, rs1, funct3, rd):
    return r_type(funct7, rs2, rs1, funct3, rd, 0x53)


def fp_r4(opcode, fmt, rs3, rs2, rs1, rm, rd):
    return (rs3 << 27) | (fmt << 25) | (rs2 << 20) | (rs1 << 15) | (rm << 12) | (rd << 7) | opcode


def fp_load(imm, rs1, width, rd):
    return i_type(imm, rs1, 2 if width == 4 else 3, rd, 0x07)


def fp_store(imm, rs2, rs1, width):
    imm &= 0xFFF
    funct3 = 2 if width == 4 else 3
    return ((imm >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | ((imm & 0x1F) << 7) | 0x27


def csr_type(csr, source, funct3, rd):
    return (csr << 20) | (source << 15) | (funct3 << 12) | (rd << 7) | 0x73


def b_type(imm, rs2, rs1, funct3):
    imm &= 0x1FFF
    return (((imm >> 12) & 1) << 31) | (((imm >> 5) & 0x3F) << 25) | (rs2 << 20) | \
           (rs1 << 15) | (funct3 << 12) | (((imm >> 1) & 0xF) << 8) | (((imm >> 11) & 1) << 7) | 0x63


def u_type(imm20, rd, opcode):
    return ((imm20 & 0xFFFFF) << 12) | (rd << 7) | opcode


def j_type(imm, rd):
    imm &= 0x1FFFFF
    return (((imm >> 20) & 1) << 31) | (((imm >> 1) & 0x3FF) << 21) | \
           (((imm >> 11) & 1) << 20) | (((imm >> 12) & 0xFF) << 12) | (rd << 7) | 0x6F


def regs(**values):
    result = [0] * 32
    for name, value in values.items():
        result[int(name[1:])] = u64(value)
    result[0] = 0
    return result


def fregs(**values):
    result = [0] * 32
    for name, value in values.items():
        result[int(name[1:])] = u64(value)
    return result


def f32_bits(value):
    return struct.unpack("<I", struct.pack("<f", float(value)))[0]


def f64_bits(value):
    return struct.unpack("<Q", struct.pack("<d", float(value)))[0]


def boxed32(bits):
    return 0xFFFFFFFF00000000 | (bits & 0xFFFFFFFF)


def memory_word(addr, value, width):
    return {addr + lane: (value >> (8 * lane)) & 0xFF for lane in range(width)}


def add_case(name, instructions, expected, expected_instret=None, initial_memory=None, expected_memory=None,
             expected_fregs=None, expected_fflags=0, expected_frm=0):
    document = {
        "name": name,
        "instructions": [f"0x{word:08x}" for word in instructions],
        "expected_instret": len(instructions) if expected_instret is None else expected_instret,
        "expected_registers": {f"x{i}": f"0x{expected[i]:016x}" for i in range(32)},
        "expected_float_registers": {
            f"f{i}": f"0x{(expected_fregs[i] if expected_fregs is not None else 0):016x}" for i in range(32)
        },
        "expected_fflags": f"0x{expected_fflags:02x}",
        "expected_frm": f"0x{expected_frm:02x}",
    }
    if initial_memory:
        document["initial_memory"] = {f"0x{addr:x}": f"0x{value:02x}" for addr, value in sorted(initial_memory.items())}
    if expected_memory:
        document["expected_memory"] = {f"0x{addr:x}": f"0x{value:02x}" for addr, value in sorted(expected_memory.items())}
    (OUT / f"{name}.json").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


ADDI = lambda imm, rs1, rd: i_type(imm, rs1, 0, rd)


# Upper immediates and control flow.
add_case("lui", [u_type(0x80000, 1, 0x37)], regs(x1=0xFFFFFFFF80000000))
add_case("auipc", [u_type(0x12345, 1, 0x17)], regs(x1=0x12345000))
add_case("jal", [j_type(8, 1), ADDI(99, 0, 2), ADDI(7, 0, 2)], regs(x1=4, x2=7), 2)
add_case("jalr", [ADDI(12, 0, 1), i_type(0, 1, 0, 2, 0x67), ADDI(99, 0, 3), ADDI(7, 0, 3)],
         regs(x1=12, x2=8, x3=7), 3)


def branch_case(name, funct3, lhs, rhs):
    add_case(name,
             [ADDI(lhs, 0, 1), ADDI(rhs, 0, 2), b_type(8, 2, 1, funct3), ADDI(99, 0, 3), ADDI(7, 0, 3)],
             regs(x1=lhs, x2=rhs, x3=7), 4)


branch_case("beq", 0, 5, 5)
branch_case("bne", 1, 5, 6)
branch_case("blt", 4, -1, 1)
branch_case("bge", 5, 1, -1)
branch_case("bltu", 6, 1, -1)
branch_case("bgeu", 7, -1, 1)

# Loads use a nonzero lane of an aligned 64-bit data-bus word.
load_bytes = {0x43: 0x80, 0x44: 0x34, 0x45: 0xF2, 0x48: 0x78, 0x49: 0x56, 0x4A: 0x34, 0x4B: 0xF2,
              0x50: 0xEF, 0x51: 0xCD, 0x52: 0xAB, 0x53: 0x89, 0x54: 0x67, 0x55: 0x45, 0x56: 0x23, 0x57: 0x81}
add_case("lb", [ADDI(0x43, 0, 1), i_type(0, 1, 0, 2, 0x03)], regs(x1=0x43, x2=-128), initial_memory=load_bytes)
add_case("lh", [ADDI(0x44, 0, 1), i_type(0, 1, 1, 2, 0x03)], regs(x1=0x44, x2=0xFFFFFFFFFFFFF234), initial_memory=load_bytes)
add_case("lw", [ADDI(0x48, 0, 1), i_type(0, 1, 2, 2, 0x03)], regs(x1=0x48, x2=0xFFFFFFFFF2345678), initial_memory=load_bytes)
add_case("ld", [ADDI(0x50, 0, 1), i_type(0, 1, 3, 2, 0x03)], regs(x1=0x50, x2=0x8123456789ABCDEF), initial_memory=load_bytes)
add_case("lbu", [ADDI(0x43, 0, 1), i_type(0, 1, 4, 2, 0x03)], regs(x1=0x43, x2=0x80), initial_memory=load_bytes)
add_case("lhu", [ADDI(0x44, 0, 1), i_type(0, 1, 5, 2, 0x03)], regs(x1=0x44, x2=0xF234), initial_memory=load_bytes)
add_case("lwu", [ADDI(0x48, 0, 1), i_type(0, 1, 6, 2, 0x03)], regs(x1=0x48, x2=0xF2345678), initial_memory=load_bytes)

# Stores verify the affected byte lanes in addition to the complete register file.
add_case("sb", [ADDI(0x43, 0, 1), ADDI(-1, 0, 2), s_type(0, 2, 1, 0)], regs(x1=0x43, x2=-1),
         expected_memory={0x43: 0xFF})
add_case("sh", [ADDI(0x46, 0, 1), ADDI(-2, 0, 2), s_type(0, 2, 1, 1)], regs(x1=0x46, x2=-2),
         expected_memory={0x46: 0xFE, 0x47: 0xFF})
add_case("sw", [ADDI(0x44, 0, 1), ADDI(-1, 0, 2), s_type(0, 2, 1, 2)], regs(x1=0x44, x2=-1),
         expected_memory={0x44: 0xFF, 0x45: 0xFF, 0x46: 0xFF, 0x47: 0xFF})
add_case("sd", [ADDI(0x48, 0, 1), ADDI(-1, 0, 2), s_type(0, 2, 1, 3)], regs(x1=0x48, x2=-1),
         expected_memory={addr: 0xFF for addr in range(0x48, 0x50)})

# OP-IMM.
add_case("addi", [ADDI(-7, 0, 1)], regs(x1=-7))
add_case("slti", [ADDI(-1, 0, 1), i_type(0, 1, 2, 2)], regs(x1=-1, x2=1))
add_case("sltiu", [ADDI(0, 0, 1), i_type(-1, 1, 3, 2)], regs(x1=0, x2=1))
add_case("xori", [ADDI(0x5A, 0, 1), i_type(0x3C, 1, 4, 2)], regs(x1=0x5A, x2=0x66))
add_case("ori", [ADDI(0x50, 0, 1), i_type(0x0F, 1, 6, 2)], regs(x1=0x50, x2=0x5F))
add_case("andi", [ADDI(0x5A, 0, 1), i_type(0x0F, 1, 7, 2)], regs(x1=0x5A, x2=0x0A))
add_case("slli", [ADDI(1, 0, 1), i_type(63, 1, 1, 2)], regs(x1=1, x2=0x8000000000000000))
add_case("srli", [ADDI(-1, 0, 1), i_type(63, 1, 5, 2)], regs(x1=-1, x2=1))
add_case("srai", [ADDI(-8, 0, 1), i_type((0x10 << 6) | 2, 1, 5, 2)], regs(x1=-8, x2=-2))

# OP.
add_case("add", [ADDI(5, 0, 1), ADDI(7, 0, 2), r_type(0, 2, 1, 0, 3)], regs(x1=5, x2=7, x3=12))
add_case("sub", [ADDI(5, 0, 1), ADDI(7, 0, 2), r_type(0x20, 2, 1, 0, 3)], regs(x1=5, x2=7, x3=-2))
add_case("sll", [ADDI(1, 0, 1), ADDI(65, 0, 2), r_type(0, 2, 1, 1, 3)], regs(x1=1, x2=65, x3=2))
add_case("slt", [ADDI(-1, 0, 1), ADDI(1, 0, 2), r_type(0, 2, 1, 2, 3)], regs(x1=-1, x2=1, x3=1))
add_case("sltu", [ADDI(1, 0, 1), ADDI(-1, 0, 2), r_type(0, 2, 1, 3, 3)], regs(x1=1, x2=-1, x3=1))
add_case("xor", [ADDI(0x5A, 0, 1), ADDI(0x3C, 0, 2), r_type(0, 2, 1, 4, 3)], regs(x1=0x5A, x2=0x3C, x3=0x66))
add_case("srl", [ADDI(-1, 0, 1), ADDI(63, 0, 2), r_type(0, 2, 1, 5, 3)], regs(x1=-1, x2=63, x3=1))
add_case("sra", [ADDI(-8, 0, 1), ADDI(2, 0, 2), r_type(0x20, 2, 1, 5, 3)], regs(x1=-8, x2=2, x3=-2))
add_case("or", [ADDI(0x50, 0, 1), ADDI(0x0F, 0, 2), r_type(0, 2, 1, 6, 3)], regs(x1=0x50, x2=0x0F, x3=0x5F))
add_case("and", [ADDI(0x5A, 0, 1), ADDI(0x0F, 0, 2), r_type(0, 2, 1, 7, 3)], regs(x1=0x5A, x2=0x0F, x3=0x0A))

# RV64 word operations.
add_case("addiw", [i_type(-1, 0, 0, 1, 0x1B)], regs(x1=-1))
add_case("slliw", [i_type(1, 0, 0, 1, 0x1B), i_type(31, 1, 1, 2, 0x1B)], regs(x1=1, x2=0xFFFFFFFF80000000))
add_case("srliw", [ADDI(-1, 0, 1), i_type(31, 1, 5, 2, 0x1B)], regs(x1=-1, x2=1))
add_case("sraiw", [i_type(1, 0, 0, 1, 0x1B), i_type(31, 1, 1, 1, 0x1B),
                    i_type((0x20 << 5) | 31, 1, 5, 2, 0x1B)], regs(x1=0xFFFFFFFF80000000, x2=-1))
add_case("addw", [ADDI(-1, 0, 1), ADDI(1, 0, 2), r_type(0, 2, 1, 0, 3, 0x3B)], regs(x1=-1, x2=1, x3=0))
add_case("subw", [ADDI(0, 0, 1), ADDI(-1, 0, 2), r_type(0x20, 2, 1, 0, 3, 0x3B)], regs(x1=0, x2=-1, x3=1))
add_case("sllw", [ADDI(1, 0, 1), ADDI(31, 0, 2), r_type(0, 2, 1, 1, 3, 0x3B)], regs(x1=1, x2=31, x3=0xFFFFFFFF80000000))
add_case("srlw", [ADDI(-1, 0, 1), ADDI(31, 0, 2), r_type(0, 2, 1, 5, 3, 0x3B)], regs(x1=-1, x2=31, x3=1))
add_case("sraw", [i_type(1, 0, 0, 1, 0x1B), i_type(31, 1, 1, 1, 0x1B), ADDI(31, 0, 2),
                   r_type(0x20, 2, 1, 5, 3, 0x3B)], regs(x1=0xFFFFFFFF80000000, x2=31, x3=-1))

add_case("fence", [0x0000000F, ADDI(7, 0, 1)], regs(x1=7))

# M extension, including signed, unsigned, high-half and word forms.
add_case("mul", [ADDI(-3, 0, 1), ADDI(7, 0, 2), r_type(1, 2, 1, 0, 3)], regs(x1=-3, x2=7, x3=-21))
add_case("mulh", [ADDI(-2, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 1, 3)], regs(x1=-2, x2=3, x3=-1))
add_case("mulhsu", [ADDI(-2, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 2, 3)], regs(x1=-2, x2=3, x3=-1))
add_case("mulhu", [ADDI(-1, 0, 1), ADDI(2, 0, 2), r_type(1, 2, 1, 3, 3)], regs(x1=-1, x2=2, x3=1))
add_case("div", [ADDI(-20, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 4, 3)], regs(x1=-20, x2=3, x3=-6))
add_case("divu", [ADDI(20, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 5, 3)], regs(x1=20, x2=3, x3=6))
add_case("rem", [ADDI(-20, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 6, 3)], regs(x1=-20, x2=3, x3=-2))
add_case("remu", [ADDI(20, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 7, 3)], regs(x1=20, x2=3, x3=2))
add_case("mulw", [ADDI(-3, 0, 1), ADDI(7, 0, 2), r_type(1, 2, 1, 0, 3, 0x3B)], regs(x1=-3, x2=7, x3=-21))
add_case("divw", [ADDI(-20, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 4, 3, 0x3B)], regs(x1=-20, x2=3, x3=-6))
add_case("divuw", [ADDI(-2, 0, 1), ADDI(2, 0, 2), r_type(1, 2, 1, 5, 3, 0x3B)], regs(x1=-2, x2=2, x3=0x7FFFFFFF))
add_case("remw", [ADDI(-20, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 6, 3, 0x3B)], regs(x1=-20, x2=3, x3=-2))
add_case("remuw", [ADDI(-2, 0, 1), ADDI(3, 0, 2), r_type(1, 2, 1, 7, 3, 0x3B)], regs(x1=-2, x2=3, x3=2))

# RV64FD.  Each arithmetic test deliberately places the operation directly after
# its loads so the same cases also exercise floating-point load-use handling.
def fp_value(value, is_double):
    bits = f64_bits(value) if is_double else f32_bits(value)
    return bits if is_double else boxed32(bits)


def fp_binary_case(name, funct7, lhs, rhs, result, is_double, funct3=0):
    width = 8 if is_double else 4
    lhs_bits = f64_bits(lhs) if is_double else f32_bits(lhs)
    rhs_bits = f64_bits(rhs) if is_double else f32_bits(rhs)
    memory = memory_word(0x100, lhs_bits, width)
    memory.update(memory_word(0x108, rhs_bits, width))
    add_case(name,
             [ADDI(0x100, 0, 1), fp_load(0, 1, width, 1), fp_load(8, 1, width, 2),
              fp_r(funct7, 2, 1, funct3, 3)],
             regs(x1=0x100), initial_memory=memory,
             expected_fregs=fregs(f1=fp_value(lhs, is_double), f2=fp_value(rhs, is_double),
                                  f3=fp_value(result, is_double)))


def fp_unary_case(name, funct7, operand, result, is_double, rs2=0, rm=0):
    width = 8 if is_double else 4
    raw = f64_bits(operand) if is_double else f32_bits(operand)
    add_case(name,
             [ADDI(0x100, 0, 1), fp_load(0, 1, width, 1), fp_r(funct7, rs2, 1, rm, 2)],
             regs(x1=0x100), initial_memory=memory_word(0x100, raw, width),
             expected_fregs=fregs(f1=fp_value(operand, is_double), f2=fp_value(result, is_double)))


def fp_fma_case(name, opcode, is_double, result):
    width = 8 if is_double else 4
    fmt = 1 if is_double else 0
    memory = memory_word(0x100, f64_bits(2.0) if is_double else f32_bits(2.0), width)
    memory.update(memory_word(0x108, f64_bits(3.0) if is_double else f32_bits(3.0), width))
    memory.update(memory_word(0x110, f64_bits(4.0) if is_double else f32_bits(4.0), width))
    add_case(name,
             [ADDI(0x100, 0, 1), fp_load(0, 1, width, 1), fp_load(8, 1, width, 2),
              fp_load(16, 1, width, 3), fp_r4(opcode, fmt, 3, 2, 1, 0, 4)],
             regs(x1=0x100), initial_memory=memory,
             expected_fregs=fregs(f1=fp_value(2.0, is_double), f2=fp_value(3.0, is_double),
                                  f3=fp_value(4.0, is_double), f4=fp_value(result, is_double)))


# Floating-point loads and stores, including FLW NaN-boxing and store-data forwarding.
add_case("flw", [ADDI(0x104, 0, 1), fp_load(0, 1, 4, 2)], regs(x1=0x104),
         initial_memory=memory_word(0x104, f32_bits(1.5), 4),
         expected_fregs=fregs(f2=fp_value(1.5, False)))
add_case("fld", [ADDI(0x108, 0, 1), fp_load(0, 1, 8, 2)], regs(x1=0x108),
         initial_memory=memory_word(0x108, f64_bits(-2.25), 8),
         expected_fregs=fregs(f2=fp_value(-2.25, True)))
add_case("f0_writable", [ADDI(0x100, 0, 1), fp_load(0, 1, 4, 0), fp_r(0x00, 0, 0, 0, 2)],
         regs(x1=0x100), initial_memory=memory_word(0x100, f32_bits(1.25), 4),
         expected_fregs=fregs(f0=fp_value(1.25, False), f2=fp_value(2.5, False)))
add_case("fsw", [ADDI(0x100, 0, 1), fp_load(0, 1, 4, 2), fp_store(8, 2, 1, 4)], regs(x1=0x100),
         initial_memory=memory_word(0x100, f32_bits(-3.5), 4),
         expected_memory=memory_word(0x108, f32_bits(-3.5), 4),
         expected_fregs=fregs(f2=fp_value(-3.5, False)))
add_case("fsd", [ADDI(0x100, 0, 1), fp_load(0, 1, 8, 2), fp_store(8, 2, 1, 8)], regs(x1=0x100),
         initial_memory=memory_word(0x100, f64_bits(6.25), 8),
         expected_memory=memory_word(0x108, f64_bits(6.25), 8),
         expected_fregs=fregs(f2=fp_value(6.25, True)))

for suffix, is_double, fmt in (("s", False, 0), ("d", True, 1)):
    fp_binary_case(f"fadd_{suffix}", 0x00 | fmt, 1.5, 2.25, 3.75, is_double)
    fp_binary_case(f"fsub_{suffix}", 0x04 | fmt, 2.25, 1.5, 0.75, is_double)
    fp_binary_case(f"fmul_{suffix}", 0x08 | fmt, 1.5, 2.0, 3.0, is_double)
    fp_binary_case(f"fdiv_{suffix}", 0x0C | fmt, 3.0, 2.0, 1.5, is_double)
    fp_unary_case(f"fsqrt_{suffix}", 0x2C | fmt, 4.0, 2.0, is_double)

    fp_fma_case(f"fmadd_{suffix}", 0x43, is_double, 10.0)
    fp_fma_case(f"fmsub_{suffix}", 0x47, is_double, 2.0)
    fp_fma_case(f"fnmsub_{suffix}", 0x4B, is_double, -2.0)
    fp_fma_case(f"fnmadd_{suffix}", 0x4F, is_double, -10.0)

    fp_binary_case(f"fsgnj_{suffix}", 0x10 | fmt, 1.5, -2.25, -1.5, is_double, 0)
    fp_binary_case(f"fsgnjn_{suffix}", 0x10 | fmt, 1.5, -2.25, 1.5, is_double, 1)
    fp_binary_case(f"fsgnjx_{suffix}", 0x10 | fmt, 1.5, -2.25, -1.5, is_double, 2)
    fp_binary_case(f"fmin_{suffix}", 0x14 | fmt, 1.5, 2.25, 1.5, is_double, 0)
    fp_binary_case(f"fmax_{suffix}", 0x14 | fmt, 1.5, 2.25, 2.25, is_double, 1)

    width = 8 if is_double else 4
    one = f64_bits(1.0) if is_double else f32_bits(1.0)
    two = f64_bits(2.0) if is_double else f32_bits(2.0)
    compare_memory = memory_word(0x100, one, width)
    compare_memory.update(memory_word(0x108, two, width))
    for mnemonic, funct3, expected in (("fle", 0, 1), ("flt", 1, 1), ("feq", 2, 0)):
        add_case(f"{mnemonic}_{suffix}",
                 [ADDI(0x100, 0, 1), fp_load(0, 1, width, 1), fp_load(8, 1, width, 2),
                  fp_r(0x50 | fmt, 2, 1, funct3, 3)],
                 regs(x1=0x100, x3=expected), initial_memory=compare_memory,
                 expected_fregs=fregs(f1=fp_value(1.0, is_double), f2=fp_value(2.0, is_double)))

    neg_inf = 0xFFF0000000000000 if is_double else 0xFF800000
    add_case(f"fclass_{suffix}",
             [ADDI(0x100, 0, 1), fp_load(0, 1, width, 1), fp_r(0x70 | fmt, 0, 1, 1, 2)],
             regs(x1=0x100, x2=1), initial_memory=memory_word(0x100, neg_inf, width),
             expected_fregs=fregs(f1=neg_inf if is_double else boxed32(neg_inf)))

# Cross-precision conversions.
add_case("fcvt_s_d", [ADDI(0x100, 0, 1), fp_load(0, 1, 8, 1), fp_r(0x20, 1, 1, 0, 2)],
         regs(x1=0x100), initial_memory=memory_word(0x100, f64_bits(1.5), 8),
         expected_fregs=fregs(f1=f64_bits(1.5), f2=boxed32(f32_bits(1.5))))
add_case("fcvt_d_s", [ADDI(0x100, 0, 1), fp_load(0, 1, 4, 1), fp_r(0x21, 0, 1, 0, 2)],
         regs(x1=0x100), initial_memory=memory_word(0x100, f32_bits(1.5), 4),
         expected_fregs=fregs(f1=boxed32(f32_bits(1.5)), f2=f64_bits(1.5)))

# Float-to-integer and integer-to-float forms for all RV64 W/WU/L/LU selectors.
for suffix, is_double, fmt in (("s", False, 0), ("d", True, 1)):
    width = 8 if is_double else 4
    for type_name, selector, source, expected in (
            ("w", 0, -4.0, -4), ("wu", 1, 4.0, 4), ("l", 2, -4.0, -4), ("lu", 3, 4.0, 4)):
        raw = f64_bits(source) if is_double else f32_bits(source)
        add_case(f"fcvt_{type_name}_{suffix}",
                 [ADDI(0x100, 0, 1), fp_load(0, 1, width, 1),
                  fp_r(0x60 | fmt, selector, 1, 0, 2)],
                 regs(x1=0x100, x2=expected), initial_memory=memory_word(0x100, raw, width),
                 expected_fregs=fregs(f1=fp_value(source, is_double)))
    for type_name, selector, source in (
            ("w", 0, -3), ("wu", 1, 7), ("l", 2, -3), ("lu", 3, 7)):
        add_case(f"fcvt_{suffix}_{type_name}",
                 [ADDI(source, 0, 1), fp_r(0x68 | fmt, selector, 1, 0, 2)],
                 regs(x1=source), expected_fregs=fregs(f2=fp_value(float(source if source >= 0 else -3), is_double)))

# Raw bit moves between integer and floating-point register files.
add_case("fmv_x_w", [ADDI(0x100, 0, 1), fp_load(0, 1, 4, 1), fp_r(0x70, 0, 1, 0, 2)],
         regs(x1=0x100, x2=0xFFFFFFFFBFC00000), initial_memory=memory_word(0x100, f32_bits(-1.5), 4),
         expected_fregs=fregs(f1=boxed32(f32_bits(-1.5))))
add_case("fmv_w_x", [ADDI(0x100, 0, 1), i_type(0, 1, 3, 2, 0x03), fp_r(0x78, 0, 2, 0, 1)],
         regs(x1=0x100, x2=0x123456783FC00000),
         initial_memory=memory_word(0x100, 0x123456783FC00000, 8),
         expected_fregs=fregs(f1=boxed32(0x3FC00000)))
add_case("fmv_x_d", [ADDI(0x100, 0, 1), fp_load(0, 1, 8, 1), fp_r(0x71, 0, 1, 0, 2)],
         regs(x1=0x100, x2=f64_bits(-1.5)), initial_memory=memory_word(0x100, f64_bits(-1.5), 8),
         expected_fregs=fregs(f1=f64_bits(-1.5)))
add_case("fmv_d_x", [ADDI(0x100, 0, 1), i_type(0, 1, 3, 2, 0x03), fp_r(0x79, 0, 2, 0, 1)],
         regs(x1=0x100, x2=f64_bits(1.5)), initial_memory=memory_word(0x100, f64_bits(1.5), 8),
         expected_fregs=fregs(f1=f64_bits(1.5)))

# Back-to-back FPU dependency and result-to-store forwarding.
dependency_memory = memory_word(0x100, f32_bits(1.5), 4)
dependency_memory.update(memory_word(0x108, f32_bits(2.0), 4))
add_case("fp_dependency", [ADDI(0x100, 0, 1), fp_load(0, 1, 4, 1), fp_load(8, 1, 4, 2),
                            fp_r(0x00, 2, 1, 0, 3), fp_r(0x08, 2, 3, 0, 4)],
         regs(x1=0x100), initial_memory=dependency_memory,
         expected_fregs=fregs(f1=fp_value(1.5, False), f2=fp_value(2.0, False),
                              f3=fp_value(3.5, False), f4=fp_value(7.0, False)))
add_case("fp_store_forward", [ADDI(0x100, 0, 1), fp_load(0, 1, 4, 1), fp_load(8, 1, 4, 2),
                               fp_r(0x00, 2, 1, 0, 3), fp_store(16, 3, 1, 4)],
         regs(x1=0x100), initial_memory=dependency_memory,
         expected_memory=memory_word(0x110, f32_bits(3.5), 4),
         expected_fregs=fregs(f1=fp_value(1.5, False), f2=fp_value(2.0, False), f3=fp_value(3.5, False)))

# Dynamic rounding-mode selection (frm resets to RNE) and sticky exception flags.
fp_binary_case("fadd_s_dyn", 0x00, 1.5, 2.25, 3.75, False, 7)
exception_memory = memory_word(0x100, f64_bits(1.0), 8)
exception_memory.update(memory_word(0x108, f64_bits(0.0), 8))
exception_memory.update(memory_word(0x110, f64_bits(-1.0), 8))
add_case("fp_exceptions",
         [ADDI(0x100, 0, 1), fp_load(0, 1, 8, 1), fp_load(8, 1, 8, 2),
          fp_r(0x0D, 2, 1, 0, 3), fp_load(16, 1, 8, 4), fp_r(0x2D, 0, 4, 0, 5)],
         regs(x1=0x100), initial_memory=exception_memory,
         expected_fregs=fregs(f1=f64_bits(1.0), f2=f64_bits(0.0), f3=f64_bits(float("inf")),
                              f4=f64_bits(-1.0), f5=0x7FF8000000000000),
         expected_fflags=0x18)

# Floating-point CSR access and a genuinely dynamic rounding operation.  The
# first case also verifies that a just-written frm value is forwarded into FPU EX.
dynamic_memory = memory_word(0x100, f32_bits(1.75), 4)
add_case("frm_dynamic",
         [csr_type(0x002, 2, 5, 2), ADDI(0x100, 0, 1), fp_load(0, 1, 4, 1),
          fp_r(0x60, 0, 1, 7, 3), csr_type(0x001, 0, 2, 4)],
         regs(x1=0x100, x2=0, x3=1, x4=1), initial_memory=dynamic_memory,
         expected_fregs=fregs(f1=boxed32(f32_bits(1.75))), expected_fflags=1, expected_frm=2)
add_case("fcsr_access",
         [ADDI(0x43, 0, 1), csr_type(0x003, 1, 1, 2),
          csr_type(0x001, 2, 7, 3), csr_type(0x002, 0, 6, 4)],
         regs(x1=0x43, x2=0, x3=3, x4=2), expected_fflags=1, expected_frm=2)

print(f"generated {len(list(OUT.glob('*.json')))} RV64IMFD instruction tests in {OUT}")
