"""Bit structures and combinational helpers of the PyMTL RV64IMFD core.

Every structure mirrors one ``typedef struct packed`` of ``svsrc/core/Core.sv``
field for field, and every helper component mirrors one ``automatic`` function
of that module. All logic lives inside ``@update`` blocks so the whole
hierarchy translates to synthesizable SystemVerilog.
"""
from pymtl3 import *


@bitstruct
class Decoded:
    """Mirrors ``decoded_t`` from Core.sv."""
    legal: Bits1
    writes_rd: Bits1
    writes_frd: Bits1
    use_rs1: Bits1
    use_rs2: Bits1
    use_frs1: Bits1
    use_frs2: Bits1
    use_frs3: Bits1
    use_imm: Bits1
    word_op: Bits1
    is_lui: Bits1
    is_auipc: Bits1
    is_jal: Bits1
    is_jalr: Bits1
    is_branch: Bits1
    is_load: Bits1
    is_store: Bits1
    is_fence: Bits1
    is_muldiv: Bits1
    is_fpu: Bits1
    is_float_mem: Bits1
    is_fp_csr: Bits1
    rd: Bits5
    rs1: Bits5
    rs2: Bits5
    frs3: Bits5
    alu_op: Bits4
    muldiv_op: Bits4
    mem_width: Bits4
    branch_op: Bits3
    mem_unsigned: Bits1
    inst: Bits32
    imm: Bits64


@bitstruct
class IfId:
    """Mirrors ``ifid_t`` from Core.sv."""
    valid: Bits1
    prediction_hit: Bits1
    pc: Bits64
    predicted_next_pc: Bits64
    inst: Bits32


@bitstruct
class IdEx:
    """Mirrors ``idex_t`` from Core.sv."""
    valid: Bits1
    prediction_hit: Bits1
    pc: Bits64
    predicted_next_pc: Bits64
    rs1_value: Bits64
    rs2_value: Bits64
    frs1_value: Bits64
    frs2_value: Bits64
    frs3_value: Bits64
    dec: Decoded


@bitstruct
class Result:
    """Mirrors ``result_t`` from Core.sv; WB ignores the memory fields."""
    valid: Bits1
    writes_rd: Bits1
    writes_frd: Bits1
    is_load: Bits1
    is_store: Bits1
    is_float_mem: Bits1
    mem_unsigned: Bits1
    writes_fflags: Bits1
    writes_frm: Bits1
    error: Bits1
    pc: Bits64
    result: Bits64
    mem_addr: Bits64
    store_data: Bits64
    error_value: Bits64
    inst: Bits32
    rd: Bits5
    fflags: Bits5
    new_fflags: Bits5
    new_frm: Bits3
    error_code: Bits3
    mem_width: Bits4


class InstructionDecode(Component):
    """Instruction decoder, a direct transcription of ``decode()``."""

    def construct(s):
        s.ins = InPort(Bits32)
        s.out = OutPort(Decoded)

        @update
        def decode():
            s.out @= Decoded()
            s.out.legal @= 1
            s.out.inst @= s.ins
            s.out.mem_width @= Bits4(8)
            s.out.rd @= s.ins[7:12]
            s.out.rs1 @= s.ins[15:20]
            s.out.rs2 @= s.ins[20:25]
            s.out.frs3 @= s.ins[27:32]
            op = s.ins[0:7]
            f3 = s.ins[12:15]
            f7 = s.ins[25:32]
            fp_op = s.ins[27:32]
            valid_rm = (f3 <= 4) | (f3 == 7)
            s.out.imm @= sext(s.ins[20:32], 64)

            if (op == 0x37) | (op == 0x17):
                s.out.is_lui @= op == 0x37
                s.out.is_auipc @= op == 0x17
                s.out.writes_rd @= 1
                s.out.imm @= sext(concat(s.ins[12:32], Bits12(0)), 64)
            elif op == 0x6f:
                s.out.is_jal @= 1
                s.out.writes_rd @= 1
                s.out.imm @= sext(concat(s.ins[31:32], s.ins[12:20],
                                         s.ins[20:21], s.ins[21:31], Bits1(0)), 64)
            elif op == 0x67:
                s.out.is_jalr @= 1
                s.out.writes_rd @= 1
                s.out.use_rs1 @= 1
                s.out.legal @= f3 == 0
            elif op == 0x63:
                s.out.is_branch @= 1
                s.out.use_rs1 @= 1
                s.out.use_rs2 @= 1
                s.out.branch_op @= f3
                s.out.imm @= sext(concat(s.ins[31:32], s.ins[7:8],
                                         s.ins[25:31], s.ins[8:12], Bits1(0)), 64)
                s.out.legal @= (f3 == 0) | (f3 == 1) | (f3 >= 4)
            elif (op == 0x03) | (op == 0x07) | (op == 0x23) | (op == 0x27):
                s.out.is_store @= (op == 0x23) | (op == 0x27)
                s.out.is_load @= ~((op == 0x23) | (op == 0x27))
                s.out.is_float_mem @= (op == 0x07) | (op == 0x27)
                s.out.use_rs1 @= 1
                s.out.use_rs2 @= s.out.is_store & ~s.out.is_float_mem
                s.out.use_frs2 @= s.out.is_store & s.out.is_float_mem
                s.out.writes_rd @= s.out.is_load & ~s.out.is_float_mem
                s.out.writes_frd @= s.out.is_load & s.out.is_float_mem
                if s.out.is_store:
                    s.out.imm @= sext(concat(s.ins[25:32], s.ins[7:12]), 64)
                s.out.mem_width @= Bits4(1) << zext(s.ins[12:14], 4)
                s.out.mem_unsigned @= s.ins[14]
                if s.out.is_float_mem:
                    s.out.legal @= (f3 == 2) | (f3 == 3)
                else:
                    s.out.legal @= (f3 <= 3) if s.out.is_store else (f3 <= 6)
            elif (op == 0x43) | (op == 0x47) | (op == 0x4b) | (op == 0x4f):
                s.out.is_fpu @= 1
                s.out.writes_frd @= 1
                s.out.use_frs1 @= 1
                s.out.use_frs2 @= 1
                s.out.use_frs3 @= 1
                s.out.legal @= (s.ins[25:27] <= 1) & valid_rm
            elif op == 0x53:
                s.out.is_fpu @= 1
                s.out.legal @= s.ins[25:27] <= 1
                if fp_op <= 3:
                    s.out.writes_frd @= 1
                    s.out.use_frs1 @= 1
                    s.out.use_frs2 @= 1
                    s.out.legal @= s.out.legal & valid_rm
                elif fp_op == 11:
                    s.out.writes_frd @= 1
                    s.out.use_frs1 @= 1
                    s.out.legal @= s.out.legal & (s.out.rs2 == 0) & valid_rm
                elif (fp_op == 4) | (fp_op == 5):
                    s.out.writes_frd @= 1
                    s.out.use_frs1 @= 1
                    s.out.use_frs2 @= 1
                    s.out.legal @= s.out.legal & ((f3 <= 2) if fp_op == 4 else (f3 <= 1))
                elif fp_op == 8:
                    s.out.writes_frd @= 1
                    s.out.use_frs1 @= 1
                    s.out.legal @= (s.out.legal & valid_rm &
                                    (((f7 == 0x20) & (s.out.rs2 == 1)) |
                                     ((f7 == 0x21) & (s.out.rs2 == 0))))
                elif fp_op == 20:
                    s.out.writes_rd @= 1
                    s.out.use_frs1 @= 1
                    s.out.use_frs2 @= 1
                    s.out.legal @= s.out.legal & (f3 <= 2)
                elif fp_op == 24:
                    s.out.writes_rd @= 1
                    s.out.use_frs1 @= 1
                    s.out.legal @= s.out.legal & (s.out.rs2 <= 3) & valid_rm
                elif fp_op == 26:
                    s.out.writes_frd @= 1
                    s.out.use_rs1 @= 1
                    s.out.legal @= s.out.legal & (s.out.rs2 <= 3) & valid_rm
                elif fp_op == 28:
                    s.out.writes_rd @= 1
                    s.out.use_frs1 @= 1
                    s.out.legal @= s.out.legal & (s.out.rs2 == 0) & (f3 <= 1)
                elif fp_op == 30:
                    s.out.writes_frd @= 1
                    s.out.use_rs1 @= 1
                    s.out.legal @= s.out.legal & (s.out.rs2 == 0) & (f3 == 0)
                else:
                    s.out.legal @= 0
            elif (op == 0x13) | (op == 0x1b) | (op == 0x33) | (op == 0x3b):
                s.out.writes_rd @= 1
                s.out.use_rs1 @= 1
                s.out.use_imm @= ~s.ins[5]
                s.out.use_rs2 @= s.ins[5]
                s.out.word_op @= s.ins[3]
                if f3 == 0:
                    s.out.alu_op @= 0      # ADD
                elif f3 == 1:
                    s.out.alu_op @= 2      # SLL
                elif f3 == 2:
                    s.out.alu_op @= 3      # SLT
                elif f3 == 3:
                    s.out.alu_op @= 4      # SLTU
                elif f3 == 4:
                    s.out.alu_op @= 5      # XOR
                elif f3 == 5:
                    s.out.alu_op @= 6      # SRL
                elif f3 == 6:
                    s.out.alu_op @= 8      # OR
                else:
                    s.out.alu_op @= 9      # AND
                if s.out.word_op & ~((f3 == 0) | (f3 == 1) | (f3 == 5)):
                    s.out.legal @= 0
                if s.out.use_imm:
                    if (f3 == 1) | (f3 == 5):
                        s.out.imm @= zext(s.ins[20:25], 64) if s.out.word_op \
                            else zext(s.ins[20:26], 64)
                        if f3 == 1:
                            s.out.legal @= (f7 == 0) if s.out.word_op else (s.ins[26:32] == 0)
                        else:
                            s.out.alu_op @= 7 if s.ins[30] else 6
                            if s.out.word_op:
                                s.out.legal @= (f7 == 0) | (f7 == 0x20)
                            else:
                                s.out.legal @= (s.ins[26:32] == 0) | (s.ins[26:32] == 0x10)
                elif f7 == 1:
                    s.out.is_muldiv @= 1
                    s.out.muldiv_op @= zext(f3, 4) + Bits4(1)
                    s.out.legal @= ~s.out.word_op | (f3 == 0) | (f3 >= 4)
                elif f7 == 0x20:
                    s.out.legal @= (f3 == 0) | (f3 == 5)
                    s.out.alu_op @= 1 if f3 == 0 else 7
                elif f7 != 0:
                    s.out.legal @= 0
            elif op == 0x73:
                s.out.is_fp_csr @= 1
                s.out.writes_rd @= 1
                s.out.use_rs1 @= (f3 >= 1) & (f3 <= 3)
                s.out.legal @= ((f3 != 0) & (f3 != 4) &
                                (s.ins[20:32] >= 1) & (s.ins[20:32] <= 3))
            elif op == 0x0f:
                s.out.is_fence @= 1
                s.out.legal @= (f3 == 0) & (s.out.rd == 0) & (s.out.rs1 == 0)
            else:
                s.out.legal @= 0

            if ~s.out.legal:
                s.out.writes_rd @= 0
                s.out.writes_frd @= 0
                s.out.use_rs1 @= 0
                s.out.use_rs2 @= 0
                s.out.use_frs1 @= 0
                s.out.use_frs2 @= 0
                s.out.use_frs3 @= 0
                s.out.is_load @= 0
                s.out.is_store @= 0
                s.out.is_muldiv @= 0
                s.out.is_fpu @= 0
                s.out.is_float_mem @= 0
                s.out.is_fp_csr @= 0


class Alu(Component):
    """Integer ALU, a direct transcription of ``alu()``."""

    def construct(s):
        s.op = InPort(Bits4)
        s.word_op = InPort()
        s.a = InPort(Bits64)
        s.b = InPort(Bits64)
        s.out = OutPort(Bits64)

        @update
        def alu():
            sh = zext(s.b[0:5], 6) if s.word_op else s.b[0:6]
            sh64 = zext(sh, 64)
            sh32 = zext(sh[0:5], 32)
            m64 = s.a >> sh64
            m32 = s.a[0:32] >> sh32
            sra32 = m32 | (Bits32(0xffffffff) << (Bits32(32) - sh32)) if s.a[31] else m32
            sra64 = m64 | (Bits64(0xffffffffffffffff) << (Bits64(64) - sh64)) if s.a[63] else m64
            r = Bits64(0)
            if s.op == 0:          # ADD
                r = s.a + s.b
            elif s.op == 1:        # SUB
                r = s.a - s.b
            elif s.op == 2:        # SLL
                r = s.a << sh64
            elif s.op == 3:        # SLT (signed)
                r = zext((s.a[63] if (s.a[63] ^ s.b[63]) else (s.a[0:63] < s.b[0:63])), 64)
            elif s.op == 4:        # SLTU
                r = zext(s.a < s.b, 64)
            elif s.op == 5:        # XOR
                r = s.a ^ s.b
            elif s.op == 6:        # SRL
                r = (zext(s.a[0:32], 64) >> sh64) if s.word_op else m64
            elif s.op == 7:        # SRA
                r = sext(sra32, 64) if s.word_op else sra64
            elif s.op == 8:        # OR
                r = s.a | s.b
            else:                  # AND
                r = s.a & s.b
            s.out @= sext(r[0:32], 64) if s.word_op else r


class ForwardValue(Component):
    """Operand bypass, a direct transcription of ``forward_value()``.

    ``floating`` is an elaboration-time constant, exactly like the SV argument.
    """

    def construct(s, floating=False):
        s.original = InPort(Bits64)
        s.used = InPort()
        s.rs = InPort(Bits5)
        s.ex = InPort(Result)
        s.wb = InPort(Result)
        s.out = OutPort(Bits64)

        @update
        def forward():
            if floating:
                ex_hit = (s.ex.valid & ~s.ex.error & ~s.ex.is_load &
                          s.ex.writes_frd & (s.ex.rd == s.rs))
                wb_hit = s.wb.valid & ~s.wb.error & s.wb.writes_frd & (s.wb.rd == s.rs)
                zero = Bits1(0)
            else:
                ex_hit = (s.ex.valid & ~s.ex.error & ~s.ex.is_load &
                          s.ex.writes_rd & (s.ex.rd == s.rs))
                wb_hit = s.wb.valid & ~s.wb.error & s.wb.writes_rd & (s.wb.rd == s.rs)
                zero = s.rs == 0
            if ~s.used | zero:
                s.out @= Bits64(0)
            elif ex_hit:
                s.out @= s.ex.result
            elif wb_hit:
                s.out @= s.wb.result
            else:
                s.out @= s.original


class Execute(Component):
    """EX-stage result builder, a direct transcription of ``execute()``."""

    def construct(s):
        s.id = InPort(IdEx)
        s.a = InPort(Bits64)
        s.b = InPort(Bits64)
        s.out = OutPort(Result)
        s.alu_b = Wire(Bits64)

        s.alu = Alu()
        s.alu.op //= s.id.dec.alu_op
        s.alu.word_op //= s.id.dec.word_op
        s.alu.a //= s.a
        s.alu.b //= s.alu_b

        @update
        def operand_select():
            s.alu_b @= s.id.dec.imm if s.id.dec.use_imm else s.b

        @update
        def execute():
            s.out @= Result()
            s.out.valid @= s.id.valid
            s.out.pc @= s.id.pc
            s.out.inst @= s.id.dec.inst
            s.out.writes_rd @= s.id.dec.writes_rd
            s.out.writes_frd @= s.id.dec.writes_frd
            s.out.rd @= s.id.dec.rd
            s.out.is_load @= s.id.dec.is_load
            s.out.is_store @= s.id.dec.is_store
            s.out.is_float_mem @= s.id.dec.is_float_mem
            s.out.mem_width @= s.id.dec.mem_width
            s.out.mem_unsigned @= s.id.dec.mem_unsigned
            s.out.mem_addr @= s.a + s.id.dec.imm
            s.out.store_data @= s.b
            if ~s.id.dec.legal:
                s.out.error @= 1
                s.out.error_code @= 1
                s.out.error_value @= zext(s.id.dec.inst, 64)
            elif s.id.dec.is_lui:
                s.out.result @= s.id.dec.imm
            elif s.id.dec.is_auipc:
                s.out.result @= s.id.pc + s.id.dec.imm
            elif s.id.dec.is_jal | s.id.dec.is_jalr:
                s.out.result @= s.id.pc + Bits64(4)
            elif s.id.dec.is_load | s.id.dec.is_store:
                if (s.out.mem_addr & (zext(s.id.dec.mem_width, 64) - Bits64(1))) != 0:
                    s.out.error @= 1
                    s.out.error_code @= 3 if s.id.dec.is_load else 4
                    s.out.error_value @= s.out.mem_addr
            elif ~s.id.dec.is_branch & ~s.id.dec.is_fence:
                s.out.result @= s.alu.out
            if s.out.error:
                s.out.writes_rd @= 0
                s.out.writes_frd @= 0
