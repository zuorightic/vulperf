"""Single in-flight RV64FD datapath matching svsrcnew/FPU.sv.

The reference splits every long combinational cone of the original FPU into
explicit one-step-per-clock states: add/subtract, multiply, fused multiply-add,
conversions and the shared normalizer/packer each own their own sequence, and
the 256-bit datapath is only ever moved one shallow step per state.  This module
mirrors that RTL state by state, register by register, so the observable
protocol *and* the cycle-level microarchitecture both match the reference.

Only ``IDLE`` with ``s1_ready`` asserts accepts a request; ``sn_ready`` marks a
stored ``sn_result``/``sn_fflags`` pair that the ``sn_valid`` handshake
consumes, and both stay stable while the response is back-pressured.
"""

from pymtl3 import *
from .common import Operand, Intermediate, Decode, RightJam
from .misc import Misc
from .FPDivSqrt import FPDivSqrt

Bits256 = mk_bits(256)


# State encoding of the reference state_t enumeration.
(IDLE, COMPUTE,
 ADD_PREP, ADD_SCALE, ADD_ALIGN, ADD_SHIFT, ADD_CMP,
 ADD_SUM0, ADD_SUM1, ADD_SUM2, ADD_SUM3, ADD_SUM4, ADD_SUM5,
 MUL_PRODUCT, MUL_TERM, MUL_SHIFT, MUL_ACC_LO, MUL_ACC_HI, MUL_DONE,
 FMA_PRODUCT, FMA_SPECIAL, FMA_SCALE0, FMA_SCALE1, FMA_ALIGN_P,
 FMA_ALIGN_C, FMA_CMP,
 FMA_SUM0, FMA_SUM1, FMA_SUM2, FMA_SUM3, FMA_SUM4, FMA_SUM5,
 CVT_PREP, CVT_SHIFT, CVT_GS, CVT_RND, CVT_RND_HI, CVT_LIMIT,
 DIV_PRESPEC0, DIV_PRESPEC1, DIV_START,
 PACK_IN, PACK_LOD, PACK_EXP, PACK_S0, PACK_SHIFT,
 PACK_SHIFT_1, PACK_SHIFT_2, PACK_SHIFT_4, PACK_SHIFT_8, PACK_SHIFT_16,
 PACK_SHIFT_32, PACK_SHIFT_64, PACK_SHIFT_128,
 PACK_S2, PACK_S3, PACK_S3_HIGH, PACK_S4, PACK_S5,
 RESPONSE, ITERATE) = range(61)

SIGN32 = Bits32(0x80000000)


class FPU(Component):
    def construct(s):
        s.rstn = InPort()
        s.s1_valid = InPort()
        s.s1_ready = OutPort()
        s.s1_inst = InPort(Bits32)
        s.s1_rs1 = InPort(Bits64)
        s.s1_rs2 = InPort(Bits64)
        s.s1_rs3 = InPort(Bits64)
        s.s1_frm = InPort(Bits8)
        s.sn_valid = InPort()
        s.sn_ready = OutPort()
        s.busy = OutPort()
        s.sn_result = OutPort(Bits64)
        s.sn_fflags = OutPort(Bits5)

        # ------------------------------------------------------------ state
        s.state = Wire(Bits7)
        s.a = Wire(Operand)
        s.b = Wire(Operand)
        s.c = Wire(Operand)
        s.computed = Wire(Intermediate)
        s.inst = Wire(Bits32)
        s.x = Wire(Bits64)
        s.d = Wire()
        s.rm = Wire(Bits3)
        empty_operand = Operand(Bits1(0), Bits1(1), Bits1(0), Bits1(0), Bits1(0),
                                Bits32(-1022), Bits53(0), Bits64(0))

        # ------------------------------------------------- decode / control
        s.op = Wire(Bits8)
        s.f7 = Wire(Bits8)
        s.f3 = Wire(Bits8)
        s.fused = Wire()
        s.input_d = Wire()
        s.input_d_a = Wire()
        s.input_fused = Wire()
        s.input_rm = Wire(Bits8)
        s.divop = Wire()
        s.sqrtop = Wire()
        s.da = Decode()
        s.db = Decode()
        s.dc = Decode()
        s.da.bits //= s.s1_rs1
        s.db.bits //= s.s1_rs2
        s.dc.bits //= s.s1_rs3
        s.da.d //= s.input_d_a
        s.db.d //= s.input_d
        s.dc.d //= s.input_d
        s.misc = Misc()
        for unit in (s.misc,):
            unit.a //= s.a
            unit.d //= s.d
        s.misc.b //= s.b
        s.misc.op //= s.op[0:5]
        s.misc.f3 //= s.f3[0:3]
        s.misc.rs1 //= s.x
        s.misc_next = Wire(Intermediate)

        # ------------------------------------------------- iterative div/sqrt
        s.immediate = Wire()
        s.prepared = Wire(Bits64)
        s.pf = Wire(Bits5)
        s.prepare_sign = Wire()
        s.prepare_scale = Wire(Bits32)
        s.iterative_divsqrt = FPDivSqrt()
        s.iterative_divsqrt.rstn //= s.rstn
        s.iterative_divsqrt.req_sqrt //= s.sqrtop
        s.iterative_divsqrt.req_sign //= s.prepare_sign
        s.iterative_divsqrt.req_scale //= s.prepare_scale

        # ------------------------------------------------------------ add/sub
        s.add_subtract = Wire()
        s.add_b_sign = Wire()
        s.add_b_raw = Wire(Bits64)
        s.add_scale_a = Wire(Bits32)
        s.add_scale_b = Wire(Bits32)
        s.add_common_scale = Wire(Bits32)
        s.add_round_scale = Wire(Bits32)
        s.add_special_q_comb = Wire()
        s.add_special_value_q_comb = Wire(Bits64)
        s.add_special_flags_q_comb = Wire(Bits5)
        s.add_scale_a_q = Wire(Bits32)
        s.add_scale_b_q = Wire(Bits32)
        s.add_common_scale_q = Wire(Bits32)
        s.add_align_amt_a = Wire(Bits32)
        s.add_align_amt_b = Wire(Bits32)
        s.add_shift_amt_a = Wire(Bits32)
        s.add_shift_amt_b = Wire(Bits32)
        s.rj_add_a = RightJam()
        s.rj_add_b = RightJam()
        s.add_mag_a = Wire(Bits256)
        s.add_mag_b = Wire(Bits256)
        s.add_mag_a_q = Wire(Bits256)
        s.add_mag_b_q = Wire(Bits256)
        s.add_sum_sel = Wire(Bits2)
        s.add_sum_sel_q = Wire(Bits2)
        s.add_sum_lo = Wire(Bits129)
        s.add_seg64 = Wire(Bits65)
        s.add_seg32 = Wire(Bits33)
        s.add_seg16 = Wire(Bits17)
        s.add_seg8a = Wire(Bits9)
        s.add_seg8b = Wire(Bits9)
        s.add_sum_carry_q = Wire()
        s.add_sum_sign = Wire()
        s.add_sum_sign_q = Wire()
        s.add_eq_sign_q = Wire()
        s.add_sign_a_q = Wire()
        s.add_sign_b_q = Wire()
        s.add_sum_lo128 = Wire(Bits128)
        s.add_sum_b1 = Wire(Bits64)
        s.add_sum_b2 = Wire(Bits32)
        s.add_sum_b3 = Wire(Bits16)
        s.add_sum_b4 = Wire(Bits8)
        s.add_sum_b5 = Wire(Bits8)
        s.add_sum = Wire(Bits256)
        s.add_zero_magnitude = Wire()

        # -------------------------------------------------------- multiply
        s.mul_sign = Wire()
        s.mul_scale = Wire(Bits32)
        s.mul_special_q_comb = Wire()
        s.mul_special_value_q_comb = Wire(Bits64)
        s.mul_special_flags_q_comb = Wire(Bits5)
        s.mul_accum_lo = Wire(Bits53)
        s.mul_accum_hi = Wire(Bits53)
        s.mul_a_index = Wire(Bits2)
        s.mul_b_index = Wire(Bits2)
        s.mul_fma = Wire()
        s.mul_term = Wire(Bits32)
        s.mul_term_q = Wire(Bits32)
        s.mul_shift = Wire(Bits32)
        s.mul_term_shifted = Wire(Bits128)
        s.mul_low_sum = Wire(Bits54)
        s.mul_carry_q = Wire()
        s.mul_term_shifted_q = Wire(Bits106)
        s.mul_term_shifted_lo = Wire(Bits53)
        s.mul_term_shifted_hi = Wire(Bits53)
        s.mul_term_hi_q = Wire(Bits53)
        s.mul_accum = Wire(Bits106)

        # ----------------------------------------------------------- fmadd
        s.fma_product_sign = Wire()
        s.fma_c_sign = Wire()
        s.fma_product_scale = Wire(Bits32)
        s.fma_c_scale = Wire(Bits32)
        s.fma_common_scale = Wire(Bits32)
        s.fma_round_scale = Wire(Bits32)
        s.fma_product_scale_q = Wire(Bits32)
        s.fma_c_scale_q = Wire(Bits32)
        s.fma_common_scale_q = Wire(Bits32)
        s.fma_round_scale_q = Wire(Bits32)
        s.fma_align_amt_p = Wire(Bits32)
        s.fma_align_amt_c = Wire(Bits32)
        s.fma_shift_amt_p = Wire(Bits32)
        s.fma_shift_amt_c = Wire(Bits32)
        s.fma_product_value = Wire(Bits106)
        s.fma_product_mag = Wire(Bits256)
        s.fma_c_mag = Wire(Bits256)
        s.fma_product_aligned = Wire(Bits256)
        s.fma_c_aligned = Wire(Bits256)
        s.rj_fma_p = RightJam()
        s.rj_fma_c = RightJam()
        s.fma_product_sign_q = Wire()
        s.fma_c_sign_q = Wire()
        s.fma_sum_take_sub = Wire()
        s.fma_sum_sel_q = Wire(Bits2)
        s.fma_sum_sign = Wire()
        s.fma_sum_q_eq_zero = Wire()
        s.fma_sum_lo = Wire(Bits129)
        s.fma_seg64 = Wire(Bits65)
        s.fma_seg32 = Wire(Bits33)
        s.fma_seg16 = Wire(Bits17)
        s.fma_seg8a = Wire(Bits9)
        s.fma_seg8b = Wire(Bits9)
        s.fma_sum_carry_q = Wire()
        s.fma_sum_b0 = Wire(Bits128)
        s.fma_sum_b1 = Wire(Bits64)
        s.fma_sum_b2 = Wire(Bits32)
        s.fma_sum_b3 = Wire(Bits16)
        s.fma_sum_b4 = Wire(Bits8)
        s.fma_sum_b5 = Wire(Bits8)
        s.fma_sum = Wire(Bits256)
        s.fma_special_ainf = Wire()
        s.fma_special_binf = Wire()
        s.fma_special_cinf = Wire()
        s.fma_special_a0 = Wire()
        s.fma_special_b0 = Wire()
        s.fma_special_c0 = Wire()
        s.fma_special_q_comb = Wire()
        s.fma_special_value_q_comb = Wire(Bits64)
        s.fma_special_flags_q_comb = Wire(Bits5)

        # ------------------------------------------------------- conversion
        s.cvt_source_double = Wire()
        s.cvt_dest_double = Wire()
        s.cvt_word_int = Wire()
        s.cvt_unsigned_int = Wire()
        s.cvt_width = Wire(Bits32)
        s.cvt_int_bits = Wire(Bits64)
        s.cvt_prep_magnitude = Wire(Bits256)
        s.cvt_prep_scale = Wire(Bits32)
        s.cvt_prep_invalid = Wire()
        s.cvt_prep_sign = Wire()
        s.cvt_prep_direct = Wire()
        s.cvt_direct_value = Wire(Bits64)
        s.cvt_prep_direct_flags = Wire(Bits5)
        s.cvt_shift_amt = Wire(Bits32)
        s.cvt_shift_comb = Wire(Bits32)
        s.cvt_shifted_comb = Wire(Bits256)
        s.cvt_sticky_rev = Wire(Bits256)
        s.cvt_sticky_comb = Wire()
        s.cvt_guard_comb = Wire()
        s.cvt_inexact_comb = Wire()
        s.cvt_increment_comb = Wire()
        s.cvt_carry_lo = Wire()
        s.cvt_signed_limit = Wire(Bits256)
        s.cvt_unsigned_limit = Wire(Bits256)
        s.cvt_limit_invalid = Wire()
        s.cvt_final_value = Wire(Bits64)
        s.cvt_final_flags = Wire(Bits5)
        s.cvt_magnitude = Wire(Bits256)
        s.cvt_scale = Wire(Bits32)
        s.cvt_integer_mag_lo = Wire(Bits32)
        s.cvt_integer_mag_hi = Wire(Bits224)
        s.cvt_integer_mag = Wire(Bits256)
        s.cvt_shift = Wire(Bits32)
        s.cvt_invalid = Wire()
        s.cvt_sign_q = Wire()
        s.cvt_guard = Wire()
        s.cvt_sticky = Wire()
        s.cvt_inexact = Wire()
        s.cvt_increment_q = Wire()

        # ---------------------------------------------------- div pre-special
        s.div_spec_q = Wire()
        s.div_spec_value_q = Wire(Bits64)
        s.div_spec_flags_q = Wire(Bits5)
        s.iter_valid = Wire()
        s.iter_sign = Wire()
        s.iter_magnitude = Wire(Bits256)
        s.iter_scale = Wire(Bits32)
        s.iter_ready = Wire()
        s.iterative_divsqrt.req_ready //= s.iter_ready
        s.iterative_divsqrt.resp_valid //= s.iter_valid
        s.iterative_divsqrt.resp_sign //= s.iter_sign
        s.iterative_divsqrt.resp_magnitude //= s.iter_magnitude
        s.iterative_divsqrt.resp_scale //= s.iter_scale

        # --------------------------------------------------------------- pack
        s.pack_direct = Wire()
        s.pack_value = Wire(Bits64)
        s.pack_flags = Wire(Bits5)
        s.pack_sign = Wire()
        s.pack_scale = Wire(Bits32)
        s.pack_magnitude = Wire(Bits256)
        s.pack_exponent = Wire(Bits32)
        s.pack_shifted = Wire(Bits256)
        s.pack_rounded_lo = Wire(Bits32)
        s.pack_rounded_hi = Wire(Bits224)
        s.pack_rounded = Wire(Bits256)
        s.pack_shift_right = Wire()
        s.pack_shift_wide = Wire()
        s.pack_shift_exact = Wire()
        s.pack_shift_remaining = Wire(Bits32)
        s.pack_shift_amount = Wire(Bits32)
        s.pack_guard = Wire()
        s.pack_sticky_q = Wire()
        s.pack_inexact = Wire()
        s.pack_increment_q = Wire()
        s.pack0_msb_q = Wire(Bits8)
        s.pack0_msb = Wire(Bits8)
        s.pack0_exponent_comb = Wire(Bits32)
        s.pack0_target_scale = Wire(Bits32)
        s.pack0_target_scale_q = Wire(Bits32)
        s.pack0_signed_shift = Wire(Bits32)
        s.pack_precision = Wire(Bits32)
        s.pack_fraction_bits = Wire(Bits32)
        s.pack_emin = Wire(Bits32)
        s.pack_emax = Wire(Bits32)
        s.pack_bias = Wire(Bits32)
        s.pack3_increment = Wire()
        s.pack4_rounded = Wire(Bits256)
        s.pack4_exponent = Wire(Bits32)
        s.pack5_normal = Wire()
        s.pack5_value = Wire(Bits64)
        s.pack5_flags = Wire(Bits5)
        s.packed_result = Wire(Bits69)

        # ================================================== combinational logic

        @update
        def control():
            fused = ((s.inst[0:7] == 0x43) | (s.inst[0:7] == 0x47)
                     | (s.inst[0:7] == 0x4b) | (s.inst[0:7] == 0x4f))
            input_fused = ((s.s1_inst[0:7] == 0x43) | (s.s1_inst[0:7] == 0x47)
                           | (s.s1_inst[0:7] == 0x4b) | (s.s1_inst[0:7] == 0x4f))
            input_d = (s.s1_inst[25:27] == 1) if input_fused else s.s1_inst[25]
            s.op @= concat(Bits3(0), s.inst[27:32])
            s.f7 @= concat(Bits1(0), s.inst[25:32])
            s.f3 @= concat(Bits5(0), s.inst[12:15])
            s.fused @= fused
            s.input_fused @= input_fused
            s.input_d @= input_d
            s.input_d_a @= (~input_d) if ((~input_fused) & (s.s1_inst[27:32] == 8)) else input_d
            s.input_rm @= s.s1_frm if s.s1_inst[12:15] == 7 else zext(s.s1_inst[12:15], 8)
            s.divop @= (s.inst[0:7] == 0x53) & (s.op == 3)
            s.sqrtop @= (s.inst[0:7] == 0x53) & (s.op == 11)
            s.busy @= s.state != IDLE
            s.s1_ready @= s.state == IDLE
            s.sn_ready @= s.state == RESPONSE

        @update
        def prepare():
            # Same priority as FPUDivSqrtPrepare, including negative quiet NaNs.
            sign = s.a.sign ^ s.b.sign
            inf_signed = concat(sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), sign, Bits8(0xff), Bits23(0))
            zero_signed = concat(sign, Bits63(0)) if s.d else \
                concat(Bits32(0xffffffff), sign, Bits31(0))
            inf_positive = concat(Bits1(0), Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), Bits1(0), Bits8(0xff), Bits23(0))
            zero_a = concat(s.a.sign, Bits63(0)) if s.d else \
                concat(Bits32(0xffffffff), s.a.sign, Bits31(0))
            nan = Bits64(0x7ff8000000000000) if s.d else Bits64(0xffffffff7fc00000)
            immediate = Bits1(1)
            prepared = nan
            pf = Bits5(0)
            if s.sqrtop:
                if s.a.snan:
                    pf = Bits5(16)
                elif s.a.nan:
                    pf = Bits5(0)
                elif s.a.sign & (~s.a.zero):
                    pf = Bits5(16)
                elif s.a.inf:
                    prepared = inf_positive
                elif s.a.zero:
                    prepared = zero_a
                else:
                    immediate = Bits1(0)
            else:
                if s.a.snan | s.b.snan:
                    pf = Bits5(16)
                elif s.a.nan | s.b.nan:
                    pf = Bits5(0)
                elif (s.a.zero & s.b.zero) | (s.a.inf & s.b.inf):
                    pf = Bits5(16)
                elif s.a.inf:
                    prepared = inf_signed
                elif s.b.inf:
                    prepared = zero_signed
                elif s.b.zero:
                    prepared = inf_signed
                    pf = Bits5(8)
                elif s.a.zero:
                    prepared = zero_signed
                else:
                    immediate = Bits1(0)
            s.immediate @= immediate
            s.prepared @= prepared
            s.pf @= pf
            s.prepare_sign @= Bits1(0) if s.sqrtop else sign
            s.prepare_scale @= (s.a.exponent - (Bits32(52) if s.d else Bits32(23))) \
                if s.sqrtop else (s.a.exponent - s.b.exponent)

        @update
        def misc_result():
            s.misc_next @= s.misc.out

        @update
        def div_request():
            s.iterative_divsqrt.req_valid @= (s.state == DIV_START) & (s.divop | s.sqrtop) & (~s.immediate)
            s.iterative_divsqrt.req_significand_a @= zext(s.a.sig, 64)
            s.iterative_divsqrt.req_significand_b @= zext(s.b.sig, 64)
            s.iterative_divsqrt.resp_ready @= s.state == ITERATE

        @update
        def add_scale():
            s.add_subtract @= s.op == 1
            s.add_b_sign @= s.b.sign ^ (s.op == 1)
            # Only a real subtraction negates b; the b==0 passthrough must
            # return the operand unchanged for adds.
            s.add_b_raw @= s.b.raw ^ ((Bits64(0x8000000000000000) if s.d
                                       else Bits64(0x80000000)) if s.op == 1 else Bits64(0))
            s.add_scale_a @= s.a.exponent - (Bits32(52) if s.d else Bits32(23))
            s.add_scale_b @= s.b.exponent - (Bits32(52) if s.d else Bits32(23))
            s.add_common_scale @= s.add_scale_a if (s.add_scale_a ^ SIGN32) >= (s.add_scale_b ^ SIGN32) else s.add_scale_b
            s.add_round_scale @= s.add_common_scale - Bits32(128)

        @update
        def add_special():
            nan = Bits64(0x7ff8000000000000) if s.d else Bits64(0xffffffff7fc00000)
            inf_a = concat(s.a.sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), s.a.sign, Bits8(0xff), Bits23(0))
            inf_b = concat(s.add_b_sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), s.add_b_sign, Bits8(0xff), Bits23(0))
            zero_sign = s.a.sign if s.a.sign == s.add_b_sign else (s.rm == 2)
            zero_sum = concat(zero_sign, Bits63(0)) if s.d else \
                concat(Bits32(0xffffffff), zero_sign, Bits31(0))
            special = Bits1(0)
            value = Bits64(0)
            flags = Bits5(0)
            if s.a.nan | s.b.nan:
                value = nan
                flags = Bits5(16) if (s.a.snan | s.b.snan) else Bits5(0)
                special = Bits1(1)
            elif s.a.inf & s.b.inf & (s.a.sign != s.add_b_sign):
                value = nan
                flags = Bits5(16)
                special = Bits1(1)
            elif s.a.inf:
                value = inf_a
                special = Bits1(1)
            elif s.b.inf:
                value = inf_b
                special = Bits1(1)
            elif s.a.zero & s.b.zero:
                value = zero_sum
                special = Bits1(1)
            elif s.a.zero:
                value = s.add_b_raw if s.d else concat(Bits32(0xffffffff), s.add_b_raw[0:32])
                special = Bits1(1)
            elif s.b.zero:
                value = s.a.raw if s.d else concat(Bits32(0xffffffff), s.a.raw[0:32])
                special = Bits1(1)
            s.add_special_q_comb @= special
            s.add_special_value_q_comb @= value
            s.add_special_flags_q_comb @= flags

        @update
        def add_align():
            s.add_shift_amt_a @= s.add_align_amt_a if (s.add_align_amt_a ^ SIGN32) >= SIGN32 else Bits32(0)
            s.add_shift_amt_b @= s.add_align_amt_b if (s.add_align_amt_b ^ SIGN32) >= SIGN32 else Bits32(0)
            s.rj_add_a.x @= zext(s.a.sig, 256) << 128
            s.rj_add_a.amount @= s.add_shift_amt_a
            s.rj_add_b.x @= zext(s.b.sig, 256) << 128
            s.rj_add_b.amount @= s.add_shift_amt_b
            s.add_mag_a @= s.rj_add_a.out
            s.add_mag_b @= s.rj_add_b.out

        @update
        def add_compare():
            if s.a.sign == s.add_b_sign:
                select = Bits2(0)
            elif s.add_mag_a_q >= s.add_mag_b_q:
                select = Bits2(1)
            else:
                select = Bits2(2)
            # Two's-complement form so one carry chain serves add and subtract.
            if s.add_sum_sel_q == 0:
                lo = zext(s.add_mag_a_q[0:128], 129) + zext(s.add_mag_b_q[0:128], 129)
            elif s.add_sum_sel_q == 1:
                lo = zext(s.add_mag_a_q[0:128], 129) + zext(~s.add_mag_b_q[0:128], 129) + Bits129(1)
            else:
                lo = zext(s.add_mag_b_q[0:128], 129) + zext(~s.add_mag_a_q[0:128], 129) + Bits129(1)
            sign = s.add_sum_sign_q
            if s.add_zero_magnitude:
                sign = s.add_sign_a_q if s.add_eq_sign_q else \
                    (s.add_sign_a_q if s.add_sign_a_q == s.add_sign_b_q else (s.rm == 2))
            s.add_sum_sel @= select
            s.add_sum_lo @= lo
            s.add_sum_sign @= sign

        @update
        def add_segments_high():
            # 64- and 32-bit segments of the same add/subtract, with the carry
            # of the low 128-bit segment and then of the 64-bit one.
            if s.add_sum_sel_q == 0:
                seg64 = zext(s.add_mag_a_q[128:192], 65) + zext(s.add_mag_b_q[128:192], 65) \
                    + zext(s.add_sum_carry_q, 65)
            elif s.add_sum_sel_q == 1:
                seg64 = zext(s.add_mag_a_q[128:192], 65) + zext(~s.add_mag_b_q[128:192], 65) \
                    + zext(s.add_sum_carry_q, 65)
            else:
                seg64 = zext(s.add_mag_b_q[128:192], 65) + zext(~s.add_mag_a_q[128:192], 65) \
                    + zext(s.add_sum_carry_q, 65)
            if s.add_sum_sel_q == 0:
                seg32 = zext(s.add_mag_a_q[192:224], 33) + zext(s.add_mag_b_q[192:224], 33) \
                    + zext(seg64[64], 33)
            elif s.add_sum_sel_q == 1:
                seg32 = zext(s.add_mag_a_q[192:224], 33) + zext(~s.add_mag_b_q[192:224], 33) \
                    + zext(seg64[64], 33)
            else:
                seg32 = zext(s.add_mag_b_q[192:224], 33) + zext(~s.add_mag_a_q[192:224], 33) \
                    + zext(seg64[64], 33)
            s.add_seg64 @= seg64
            s.add_seg32 @= seg32

        @update
        def add_segments_low():
            if s.add_sum_sel_q == 0:
                s.add_seg16 @= zext(s.add_mag_a_q[224:240], 17) + zext(s.add_mag_b_q[224:240], 17) \
                    + zext(s.add_sum_carry_q, 17)
            elif s.add_sum_sel_q == 1:
                s.add_seg16 @= zext(s.add_mag_a_q[224:240], 17) + zext(~s.add_mag_b_q[224:240], 17) \
                    + zext(s.add_sum_carry_q, 17)
            else:
                s.add_seg16 @= zext(s.add_mag_b_q[224:240], 17) + zext(~s.add_mag_a_q[224:240], 17) \
                    + zext(s.add_sum_carry_q, 17)
            if s.add_sum_sel_q == 0:
                s.add_seg8a @= zext(s.add_mag_a_q[240:248], 9) + zext(s.add_mag_b_q[240:248], 9) \
                    + zext(s.add_sum_carry_q, 9)
            elif s.add_sum_sel_q == 1:
                s.add_seg8a @= zext(s.add_mag_a_q[240:248], 9) + zext(~s.add_mag_b_q[240:248], 9) \
                    + zext(s.add_sum_carry_q, 9)
            else:
                s.add_seg8a @= zext(s.add_mag_b_q[240:248], 9) + zext(~s.add_mag_a_q[240:248], 9) \
                    + zext(s.add_sum_carry_q, 9)
            if s.add_sum_sel_q == 0:
                s.add_seg8b @= zext(s.add_mag_a_q[248:256], 9) + zext(s.add_mag_b_q[248:256], 9) \
                    + zext(s.add_sum_carry_q, 9)
            elif s.add_sum_sel_q == 1:
                s.add_seg8b @= zext(s.add_mag_a_q[248:256], 9) + zext(~s.add_mag_b_q[248:256], 9) \
                    + zext(s.add_sum_carry_q, 9)
            else:
                s.add_seg8b @= zext(s.add_mag_b_q[248:256], 9) + zext(~s.add_mag_a_q[248:256], 9) \
                    + zext(s.add_sum_carry_q, 9)

        @update
        def add_sum_value():
            s.add_sum @= concat(s.add_sum_b5, s.add_sum_b4, s.add_sum_b3,
                                s.add_sum_b2, s.add_sum_b1, s.add_sum_lo128)
            s.add_zero_magnitude @= s.add_sum == Bits256(0)

        @update
        def fma_sum_value():
            s.fma_sum @= concat(s.fma_sum_b5, s.fma_sum_b4, s.fma_sum_b3,
                                s.fma_sum_b2, s.fma_sum_b1, s.fma_sum_b0)

        @update
        def mul_accumulated():
            s.mul_accum @= concat(s.mul_accum_hi, s.mul_accum_lo)

        @update
        def multiply_front():
            sign = s.a.sign ^ s.b.sign
            nan = Bits64(0x7ff8000000000000) if s.d else Bits64(0xffffffff7fc00000)
            inf = concat(sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), sign, Bits8(0xff), Bits23(0))
            zero = concat(sign, Bits63(0)) if s.d else \
                concat(Bits32(0xffffffff), sign, Bits31(0))
            s.mul_sign @= sign
            s.mul_scale @= s.a.exponent + s.b.exponent - (Bits32(104) if s.d else Bits32(46))
            special = Bits1(1)
            value = nan
            flags = Bits5(0)
            if s.a.snan | s.b.snan:
                flags = Bits5(16)
            elif s.a.nan | s.b.nan:
                flags = Bits5(0)
            elif (s.a.inf & s.b.zero) | (s.a.zero & s.b.inf):
                flags = Bits5(16)
            elif s.a.inf | s.b.inf:
                value = inf
            elif s.a.zero | s.b.zero:
                value = zero
            else:
                special = Bits1(0)
            s.mul_special_q_comb @= special
            s.mul_special_value_q_comb @= value
            s.mul_special_flags_q_comb @= flags

        @update
        def fma_scale():
            product_scale = s.a.exponent + s.b.exponent - (Bits32(104) if s.d else Bits32(46))
            c_scale = s.c.exponent - (Bits32(52) if s.d else Bits32(23))
            s.fma_product_sign @= s.a.sign ^ s.b.sign ^ ((s.inst[0:7] == 0x4b)
                                                         | (s.inst[0:7] == 0x4f))
            s.fma_c_sign @= s.c.sign ^ ((s.inst[0:7] == 0x47) | (s.inst[0:7] == 0x4f))
            s.fma_product_scale @= product_scale
            s.fma_c_scale @= c_scale
            s.fma_common_scale @= product_scale if (product_scale ^ SIGN32) >= (c_scale ^ SIGN32) else c_scale
            s.fma_round_scale @= (product_scale if (product_scale ^ SIGN32) >= (c_scale ^ SIGN32)
                                  else c_scale) - Bits32(128)

        @update
        def fma_special_class():
            # Decode-only class bits: no exponent arithmetic on this cone.
            s.fma_special_ainf @= s.a.inf
            s.fma_special_binf @= s.b.inf
            s.fma_special_cinf @= s.c.inf
            s.fma_special_a0 @= s.a.zero
            s.fma_special_b0 @= s.b.zero
            s.fma_special_c0 @= s.c.zero

        @update
        def fma_special():
            nan = Bits64(0x7ff8000000000000) if s.d else Bits64(0xffffffff7fc00000)
            inf_p = concat(s.fma_product_sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), s.fma_product_sign, Bits8(0xff), Bits23(0))
            inf_c = concat(s.fma_c_sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                concat(Bits32(0xffffffff), s.fma_c_sign, Bits8(0xff), Bits23(0))
            special = Bits1(1)
            value = nan
            flags = Bits5(0)
            if s.a.snan | s.b.snan | s.c.snan | (s.fma_special_ainf & s.fma_special_b0) \
                    | (s.fma_special_a0 & s.fma_special_binf):
                flags = Bits5(16)
            elif s.a.nan | s.b.nan | s.c.nan:
                flags = Bits5(0)
            elif (s.fma_special_ainf | s.fma_special_binf) & s.fma_special_cinf \
                    & (s.fma_product_sign != s.fma_c_sign):
                flags = Bits5(16)
            elif s.fma_special_ainf | s.fma_special_binf:
                value = inf_p
            elif s.fma_special_cinf:
                value = inf_c
            else:
                special = Bits1(0)
            s.fma_special_q_comb @= special
            s.fma_special_value_q_comb @= value
            s.fma_special_flags_q_comb @= flags

        @update
        def multiply_term():
            if s.mul_a_index == 0:
                a_chunk = s.a.sig[0:16]
            elif s.mul_a_index == 1:
                a_chunk = s.a.sig[16:32]
            elif s.mul_a_index == 2:
                a_chunk = s.a.sig[32:48]
            else:
                a_chunk = zext(s.a.sig[48:53], 16)
            if s.mul_b_index == 0:
                b_chunk = s.b.sig[0:16]
            elif s.mul_b_index == 1:
                b_chunk = s.b.sig[16:32]
            elif s.mul_b_index == 2:
                b_chunk = s.b.sig[32:48]
            else:
                b_chunk = zext(s.b.sig[48:53], 16)
            s.mul_term @= zext(a_chunk, 32) * zext(b_chunk, 32)
            shift = (zext(s.mul_a_index, 32) << 4) + (zext(s.mul_b_index, 32) << 4)
            s.mul_shift @= shift
            s.mul_term_shifted @= zext(s.mul_term_q, 128) << zext(shift, 128)
            s.mul_term_shifted_lo @= s.mul_term_shifted[0:53]
            s.mul_term_shifted_hi @= s.mul_term_shifted[53:106]
            # True carry out of the low 53-bit accumulation half.
            s.mul_low_sum @= zext(s.mul_accum_lo, 54) + zext(s.mul_term_shifted_lo, 54)

        @update
        def fma_align():
            s.fma_shift_amt_p @= s.fma_align_amt_p if (s.fma_align_amt_p ^ SIGN32) >= SIGN32 else Bits32(0)
            s.fma_shift_amt_c @= s.fma_align_amt_c if (s.fma_align_amt_c ^ SIGN32) >= SIGN32 else Bits32(0)
            s.rj_fma_p.x @= concat(Bits22(0), s.fma_product_value, Bits128(0))
            s.rj_fma_p.amount @= s.fma_shift_amt_p
            s.rj_fma_c.x @= zext(s.c.sig, 256) << 128
            s.rj_fma_c.amount @= s.fma_shift_amt_c
            s.fma_product_aligned @= s.rj_fma_p.out
            s.fma_c_aligned @= s.rj_fma_c.out

        @update
        def fma_compare():
            if s.fma_product_sign_q == s.fma_c_sign_q:
                take_sub = Bits1(0)
            elif s.fma_product_mag >= s.fma_c_mag:
                take_sub = Bits1(1)
            else:
                take_sub = Bits1(1)
            sign = s.fma_c_sign_q if s.fma_sum_sel_q == 2 else s.fma_product_sign_q
            if s.fma_sum_q_eq_zero:
                sign = s.fma_product_sign_q if (s.fma_product_sign_q == s.fma_c_sign_q) \
                    else (s.rm == 2)
            s.fma_sum_take_sub @= take_sub
            s.fma_sum_sign @= sign

        @update
        def fma_segments_low():
            if s.fma_sum_sel_q == 0:
                s.fma_sum_lo @= zext(s.fma_product_mag[0:128], 129) \
                    + zext(s.fma_c_mag[0:128], 129)
            elif s.fma_sum_sel_q == 1:
                s.fma_sum_lo @= zext(s.fma_product_mag[0:128], 129) \
                    + zext(~s.fma_c_mag[0:128], 129) + Bits129(1)
            else:
                s.fma_sum_lo @= zext(s.fma_c_mag[0:128], 129) \
                    + zext(~s.fma_product_mag[0:128], 129) + Bits129(1)

        @update
        def fma_segments_high():
            if s.fma_sum_sel_q == 0:
                seg64 = zext(s.fma_product_mag[128:192], 65) + zext(s.fma_c_mag[128:192], 65) \
                    + zext(s.fma_sum_carry_q, 65)
            elif s.fma_sum_sel_q == 1:
                seg64 = zext(s.fma_product_mag[128:192], 65) + zext(~s.fma_c_mag[128:192], 65) \
                    + zext(s.fma_sum_carry_q, 65)
            else:
                seg64 = zext(s.fma_c_mag[128:192], 65) + zext(~s.fma_product_mag[128:192], 65) \
                    + zext(s.fma_sum_carry_q, 65)
            if s.fma_sum_sel_q == 0:
                seg32 = zext(s.fma_product_mag[192:224], 33) + zext(s.fma_c_mag[192:224], 33) \
                    + zext(seg64[64], 33)
            elif s.fma_sum_sel_q == 1:
                seg32 = zext(s.fma_product_mag[192:224], 33) + zext(~s.fma_c_mag[192:224], 33) \
                    + zext(seg64[64], 33)
            else:
                seg32 = zext(s.fma_c_mag[192:224], 33) + zext(~s.fma_product_mag[192:224], 33) \
                    + zext(seg64[64], 33)
            s.fma_seg64 @= seg64
            s.fma_seg32 @= seg32

        @update
        def fma_segments_rest():
            if s.fma_sum_sel_q == 0:
                s.fma_seg16 @= zext(s.fma_product_mag[224:240], 17) + zext(s.fma_c_mag[224:240], 17) \
                    + zext(s.fma_sum_carry_q, 17)
            elif s.fma_sum_sel_q == 1:
                s.fma_seg16 @= zext(s.fma_product_mag[224:240], 17) + zext(~s.fma_c_mag[224:240], 17) \
                    + zext(s.fma_sum_carry_q, 17)
            else:
                s.fma_seg16 @= zext(s.fma_c_mag[224:240], 17) + zext(~s.fma_product_mag[224:240], 17) \
                    + zext(s.fma_sum_carry_q, 17)
            if s.fma_sum_sel_q == 0:
                s.fma_seg8a @= zext(s.fma_product_mag[240:248], 9) + zext(s.fma_c_mag[240:248], 9) \
                    + zext(s.fma_sum_carry_q, 9)
            elif s.fma_sum_sel_q == 1:
                s.fma_seg8a @= zext(s.fma_product_mag[240:248], 9) + zext(~s.fma_c_mag[240:248], 9) \
                    + zext(s.fma_sum_carry_q, 9)
            else:
                s.fma_seg8a @= zext(s.fma_c_mag[240:248], 9) + zext(~s.fma_product_mag[240:248], 9) \
                    + zext(s.fma_sum_carry_q, 9)
            if s.fma_sum_sel_q == 0:
                s.fma_seg8b @= zext(s.fma_product_mag[248:256], 9) + zext(s.fma_c_mag[248:256], 9) \
                    + zext(s.fma_sum_carry_q, 9)
            elif s.fma_sum_sel_q == 1:
                s.fma_seg8b @= zext(s.fma_product_mag[248:256], 9) + zext(~s.fma_c_mag[248:256], 9) \
                    + zext(s.fma_sum_carry_q, 9)
            else:
                s.fma_seg8b @= zext(s.fma_c_mag[248:256], 9) + zext(~s.fma_product_mag[248:256], 9) \
                    + zext(s.fma_sum_carry_q, 9)

        @update
        def convert_prepare():
            source_double = (~s.f7[0]) if s.op == 8 else s.d
            dest_double = s.f7[0] if s.op == 8 else s.d
            word_int = (s.inst[20:25] == 0) | (s.inst[20:25] == 1)
            unsigned_int = (s.inst[20:25] == 1) | (s.inst[20:25] == 3)
            int_bits = s.x & (Bits64(0xffffffff) if word_int else Bits64(0xffffffffffffffff))
            s.cvt_source_double @= source_double
            s.cvt_dest_double @= dest_double
            s.cvt_word_int @= word_int
            s.cvt_unsigned_int @= unsigned_int
            s.cvt_width @= Bits32(32) if word_int else Bits32(64)
            s.cvt_int_bits @= int_bits
            magnitude = zext(s.a.sig, 256)
            scale = s.a.exponent - (Bits32(52) if source_double else Bits32(23))
            sign = s.a.sign
            abs_bits = Bits64(0)
            dest_nan = Bits64(0)
            dest_inf = Bits64(0)
            dest_zero = Bits64(0)
            direct = Bits1(1)
            value = Bits64(0x7ff8000000000000) if s.d else Bits64(0xffffffff7fc00000)
            flags = Bits5(16)
            if s.op == 8:
                dest_nan = Bits64(0x7ff8000000000000) if dest_double else Bits64(0xffffffff7fc00000)
                dest_inf = (concat(s.a.sign, Bits11(0x7ff), Bits52(0)) if dest_double
                            else concat(Bits32(0xffffffff), s.a.sign, Bits8(0xff), Bits23(0)))
                dest_zero = (concat(s.a.sign, Bits63(0)) if dest_double
                             else concat(Bits32(0xffffffff), s.a.sign, Bits31(0)))
                flags = Bits5(16) if s.a.snan else Bits5(0)
                value = dest_nan
                if s.a.nan:
                    direct = Bits1(1)
                elif s.a.inf:
                    value = dest_inf
                elif s.a.zero:
                    value = dest_zero
                else:
                    direct = Bits1(0)
            elif s.op == 26:
                sign = (~unsigned_int) & (int_bits[31] if word_int
                                          else int_bits[63])
                abs_bits = ((Bits64(0) - int_bits)
                            & (Bits64(0xffffffff) if word_int
                               else Bits64(0xffffffffffffffff))) if sign else int_bits
                direct = Bits1(0)
                magnitude = zext(abs_bits, 256)
                scale = Bits32(0)
            elif s.op == 24:
                direct = Bits1(0)
            s.cvt_prep_magnitude @= magnitude
            s.cvt_prep_scale @= scale
            s.cvt_prep_invalid @= s.a.nan | s.a.inf
            s.cvt_prep_sign @= sign
            s.cvt_prep_direct @= direct
            s.cvt_direct_value @= value
            s.cvt_prep_direct_flags @= flags

        @update
        def convert_shift():
            amount = Bits32(0)
            shift_amt = Bits32(0)
            shifted = Bits256(0)
            if (s.cvt_scale ^ SIGN32) >= SIGN32:
                shifted = s.cvt_magnitude << zext(s.cvt_scale, 256)
                s.cvt_shift_amt @= Bits32(0)
                s.cvt_shifted_comb @= shifted
                s.cvt_shift_comb @= Bits32(0)
            else:
                amount = Bits32(0) - s.cvt_scale
                shift_amt = Bits32(256) if amount >= 256 else amount
                shifted = (s.cvt_magnitude >> zext(shift_amt, 256)) if amount < 256 else Bits256(0)
                s.cvt_shift_amt @= shift_amt
                s.cvt_shift_comb @= amount
                s.cvt_shifted_comb @= shifted

        @update
        def convert_sticky():
            # A bit reversal turns the low-bit OR into a right shift, exactly as
            # the reference does, instead of a wide variable left shift.  The
            # reversal is pure rewiring once the loop is unrolled, so the shift
            # amount is kept in 32 bits to stay clear of index truncation.
            rev = Bits256(0)
            for i in range(256):
                rev = rev | (zext(s.cvt_magnitude[255 - i], 256) << zext(Bits32(i), 256))
            s.cvt_sticky_rev @= rev
            if s.cvt_shift > 256:
                s.cvt_sticky_comb @= s.cvt_magnitude != 0
            elif s.cvt_shift != 0:
                s.cvt_sticky_comb @= (rev >> zext(Bits32(257) - s.cvt_shift, 256)) != 0
            else:
                s.cvt_sticky_comb @= Bits1(0)

        @update
        def convert_guard():
            if (s.cvt_shift != 0) & (s.cvt_shift <= 256):
                s.cvt_guard_comb @= trunc(s.cvt_magnitude >> zext(s.cvt_shift - Bits32(1), 256), 1)
            else:
                s.cvt_guard_comb @= Bits1(0)

        @update
        def convert_round():
            inexact = s.cvt_guard_comb | s.cvt_sticky_comb
            s.cvt_inexact_comb @= inexact
            s.cvt_increment_comb @= ((s.rm == 0) & s.cvt_guard_comb
                                     & (s.cvt_sticky_comb | s.cvt_integer_mag[0])) \
                | ((s.rm == 2) & s.a.sign & inexact) \
                | ((s.rm == 3) & (~s.a.sign) & inexact) \
                | ((s.rm == 4) & s.cvt_guard_comb)
            s.cvt_carry_lo @= s.cvt_increment_q & (s.cvt_integer_mag_lo == 0)

        @update
        def convert_limit():
            integer_mag = concat(s.cvt_integer_mag_hi, s.cvt_integer_mag_lo)
            s.cvt_integer_mag @= integer_mag
            signed_limit = Bits256(1) << zext(s.cvt_width - Bits32(1), 256)
            unsigned_limit = (Bits256(1) << zext(s.cvt_width, 256)) - Bits256(1)
            s.cvt_signed_limit @= signed_limit
            s.cvt_unsigned_limit @= unsigned_limit
            invalid = s.cvt_invalid
            if s.cvt_unsigned_int:
                if (s.a.sign & (integer_mag != 0)) | (integer_mag > unsigned_limit):
                    invalid = Bits1(1)
            elif ((~s.a.sign) & (integer_mag >= signed_limit)) \
                    | (s.a.sign & (integer_mag > signed_limit)):
                invalid = Bits1(1)
            s.cvt_limit_invalid @= invalid
            if invalid:
                if s.cvt_unsigned_int:
                    if s.a.sign & (~s.a.nan):
                        value = Bits64(0)
                    else:
                        value = Bits64(0xffffffff) if s.cvt_word_int else Bits64(0xffffffffffffffff)
                elif s.a.sign & (~s.a.nan):
                    value = Bits64(0x80000000) if s.cvt_word_int else Bits64(0x8000000000000000)
                else:
                    value = Bits64(0x7fffffff) if s.cvt_word_int else Bits64(0x7fffffffffffffff)
            else:
                value = (Bits64(0) - integer_mag[0:64]) if s.cvt_sign_q \
                    else integer_mag[0:64]
            # Word results are sign-extended after the (possible) negation,
            # including the saturated encodings above.
            if s.cvt_word_int:
                value = sext(value[0:32], 64)
            s.cvt_final_value @= value
            s.cvt_final_flags @= Bits5(16) if invalid else concat(Bits4(0), s.cvt_inexact)

        @update
        def pack_index():
            # 16 chunk priorities merged as a tree, as in the reference; a
            # 256-bit serial priority chain would dominate this state.
            # Each level packs its entries with constant shifts (index i at
            # bit 10*i) because PyMTL types loop indices narrow, so variable
            # 10*i shifts would be truncated in the generated RTL.
            chunk = Bits160(0)
            for k in range(16):
                v = s.pack_magnitude[16*k:16*k+16]
                p = Bits10(0)
                for b in range(16):
                    if v[b]:
                        p = concat(Bits2(1), Bits4(k), Bits4(b))
                chunk = (chunk >> 10) | (zext(p, 160) << 150)
            pair = Bits80(0)
            for j1 in range(8):
                hi = chunk[10*(2*j1+1):10*(2*j1+1)+10]
                lo = chunk[10*(2*j1):10*(2*j1)+10]
                pair = (pair >> 10) | (zext(hi if hi[8] else lo, 80) << 70)
            quad = Bits40(0)
            for j2 in range(4):
                hi = pair[10*(2*j2+1):10*(2*j2+1)+10]
                lo = pair[10*(2*j2):10*(2*j2)+10]
                quad = (quad >> 10) | (zext(hi if hi[8] else lo, 40) << 30)
            octet = Bits20(0)
            for j3 in range(2):
                hi = quad[10*(2*j3+1):10*(2*j3+1)+10]
                lo = quad[10*(2*j3):10*(2*j3)+10]
                octet = (octet >> 10) | (zext(hi if hi[8] else lo, 20) << 10)
            selected = octet[10:20] if octet[18] else octet[0:10]
            s.pack0_msb @= selected[0:8] if selected[8] else Bits8(0)

        @update
        def pack_scale_calc():
            precision = Bits32(53) if s.d else Bits32(24)
            fraction_bits = precision - Bits32(1)
            emin = Bits32(-1022) if s.d else Bits32(-126)
            emax = Bits32(1023) if s.d else Bits32(127)
            bias = Bits32(1023) if s.d else Bits32(127)
            s.pack_precision @= precision
            s.pack_fraction_bits @= fraction_bits
            s.pack_emin @= emin
            s.pack_emax @= emax
            s.pack_bias @= bias
            s.pack0_exponent_comb @= s.pack_scale + zext(s.pack0_msb_q, 32)
            s.pack0_target_scale @= (s.pack_exponent - fraction_bits) \
                if (s.pack_exponent ^ SIGN32) >= (emin ^ SIGN32) else (emin - fraction_bits)
            s.pack0_signed_shift @= s.pack0_target_scale_q - s.pack_scale

        @update
        def pack_increment():
            s.pack3_increment @= ((s.rm == 0) & s.pack_guard
                                  & (s.pack_sticky_q | s.pack_rounded[0])) \
                | ((s.rm == 2) & s.pack_sign & (s.pack_guard | s.pack_sticky_q)) \
                | ((s.rm == 3) & (~s.pack_sign) & (s.pack_guard | s.pack_sticky_q)) \
                | ((s.rm == 4) & s.pack_guard)

        @update
        def pack_shift_amount_calc():
            # Magnitude of the normalization shift, saturated at 256 exactly as
            # the reference does (a 256 step then disables every shift stage).
            s.pack_shift_amount @= s.pack0_signed_shift \
                if (s.pack0_signed_shift ^ SIGN32) >= SIGN32 \
                else (Bits32(0) - s.pack0_signed_shift)

        @update
        def pack_normalize():
            if trunc(s.pack_rounded >> zext(s.pack_precision, 256), 1):
                s.pack4_rounded @= s.pack_rounded >> 1
                s.pack4_exponent @= s.pack_exponent + Bits32(1)
            else:
                s.pack4_rounded @= s.pack_rounded
                s.pack4_exponent @= s.pack_exponent

        @update
        def pack_encode():
            rounded = concat(s.pack_rounded_hi, s.pack_rounded_lo)
            s.pack_rounded @= rounded
            value = concat(s.pack_sign, Bits63(0)) if s.d else \
                concat(Bits32(0xffffffff), s.pack_sign, Bits31(0))
            exponent = Bits32(0)
            normal = trunc(rounded >> zext(s.pack_fraction_bits, 256), 1)
            flags = concat(Bits3(0), (~normal) & s.pack_inexact, s.pack_inexact)
            if (s.pack_emax ^ SIGN32) < (s.pack_exponent ^ SIGN32):
                flags = Bits5(5)
                if (s.rm == 0) | (s.rm == 4) | ((s.rm == 3) & (~s.pack_sign)) \
                        | ((s.rm == 2) & s.pack_sign):
                    value = concat(s.pack_sign, Bits11(0x7ff), Bits52(0)) if s.d else \
                        concat(Bits32(0xffffffff), s.pack_sign, Bits8(0xff), Bits23(0))
                else:
                    value = concat(s.pack_sign, Bits11(0x7fe), Bits52(0xfffffffffffff)) if s.d else \
                        concat(Bits32(0xffffffff), s.pack_sign, Bits8(0xfe), Bits23(0x7fffff))
            elif s.d:
                exponent = (s.pack_emin if (s.pack_exponent ^ SIGN32) < (s.pack_emin ^ SIGN32)
                            else s.pack_exponent) + s.pack_bias
                value = concat(s.pack_sign, exponent[0:11] if normal else Bits11(0),
                               rounded[0:52])
            else:
                exponent = (s.pack_emin if (s.pack_exponent ^ SIGN32) < (s.pack_emin ^ SIGN32)
                            else s.pack_exponent) + s.pack_bias
                value = concat(Bits32(0xffffffff), s.pack_sign,
                               exponent[0:8] if normal else Bits8(0),
                               rounded[0:23])
            s.pack5_normal @= normal
            s.pack5_value @= value
            s.pack5_flags @= flags

        @update
        def pack_result():
            s.packed_result @= concat(s.pack_flags, s.pack_value) if s.pack_direct \
                else concat(s.pack5_flags, s.pack5_value)

        # ======================================================== state machine

        @update_ff
        def registers():
            if ~s.rstn:
                # Same reset set as the reference: only the registers that could
                # leak into a result are cleared.  Everything else holds its
                # value and is written before it is read, exactly as upstream.
                s.state <<= IDLE
                s.inst <<= 0
                s.x <<= 0
                s.d <<= 0
                s.rm <<= 0
                s.a <<= empty_operand
                s.b <<= empty_operand
                s.c <<= empty_operand
                s.computed <<= Intermediate()
                s.sn_result <<= 0
                s.sn_fflags <<= 0
                s.add_mag_a_q <<= 0
                s.add_mag_b_q <<= 0
                s.mul_accum_lo <<= 0
                s.mul_accum_hi <<= 0
                s.mul_a_index <<= 0
                s.mul_b_index <<= 0
                s.mul_fma <<= 0
                s.mul_term_q <<= 0
                s.mul_term_shifted_q <<= 0
                s.fma_product_value <<= 0
                s.fma_product_mag <<= 0
                s.fma_c_mag <<= 0
                s.cvt_magnitude <<= 0
                s.cvt_scale <<= 0
                s.cvt_integer_mag_lo <<= 0
                s.cvt_integer_mag_hi <<= 0
                s.cvt_shift <<= 0
                s.cvt_invalid <<= 0
                s.cvt_guard <<= 0
                s.cvt_sticky <<= 0
                s.cvt_inexact <<= 0
            else:
                if s.state == IDLE:
                    if s.s1_valid:
                        # Stage 1: decode/unpack, then register operands and controls.
                        s.a <<= s.da.out
                        s.b <<= s.db.out
                        s.c <<= s.dc.out
                        s.inst <<= s.s1_inst
                        s.x <<= s.s1_rs1
                        s.d <<= s.input_d
                        s.rm <<= s.input_rm[0:3] if s.input_rm <= 4 else Bits3(0)
                        s.state <<= COMPUTE
                elif s.state == COMPUTE:
                    if s.divop | s.sqrtop:
                        s.state <<= DIV_PRESPEC0
                    elif s.fused:
                        s.state <<= FMA_PRODUCT
                    elif (s.op == 0) | (s.op == 1):
                        s.state <<= ADD_PREP
                    elif s.op == 2:
                        s.state <<= MUL_PRODUCT
                    elif (s.op == 8) | (s.op == 24) | (s.op == 26):
                        s.state <<= CVT_PREP
                    else:
                        s.computed <<= s.misc_next
                        s.state <<= PACK_IN
                elif s.state == ADD_PREP:
                    if s.add_special_q_comb:
                        s.computed <<= Intermediate(Bits1(1), s.add_special_value_q_comb,
                                                    s.add_special_flags_q_comb, Bits1(0),
                                                    Bits256(0), Bits32(0))
                        s.state <<= PACK_IN
                    else:
                        s.add_scale_a_q <<= s.add_scale_a
                        s.add_scale_b_q <<= s.add_scale_b
                        s.state <<= ADD_SCALE
                elif s.state == ADD_SCALE:
                    s.add_common_scale_q <<= s.add_common_scale
                    s.state <<= ADD_ALIGN
                elif s.state == ADD_ALIGN:
                    s.add_align_amt_a <<= s.add_common_scale_q - s.add_scale_a_q
                    s.add_align_amt_b <<= s.add_common_scale_q - s.add_scale_b_q
                    s.state <<= ADD_SHIFT
                elif s.state == ADD_SHIFT:
                    s.add_mag_a_q <<= s.add_mag_a
                    s.add_mag_b_q <<= s.add_mag_b
                    s.state <<= ADD_CMP
                elif s.state == ADD_CMP:
                    s.add_eq_sign_q <<= s.a.sign == s.add_b_sign
                    s.add_sign_a_q <<= s.a.sign
                    s.add_sign_b_q <<= s.add_b_sign
                    s.add_sum_sel_q <<= s.add_sum_sel
                    if s.add_sum_sel == 0:
                        s.add_sum_sign_q <<= s.a.sign
                    elif s.add_sum_sel == 1:
                        s.add_sum_sign_q <<= s.a.sign
                    else:
                        s.add_sum_sign_q <<= s.add_b_sign
                    s.state <<= ADD_SUM0
                elif s.state == ADD_SUM0:
                    s.add_sum_lo128 <<= s.add_sum_lo[0:128]
                    s.add_sum_carry_q <<= s.add_sum_lo[128]
                    s.state <<= ADD_SUM1
                elif s.state == ADD_SUM1:
                    s.add_sum_b1 <<= s.add_seg64[0:64]
                    s.add_sum_b2 <<= s.add_seg32[0:32]
                    s.add_sum_carry_q <<= s.add_seg32[32]
                    s.state <<= ADD_SUM2
                elif s.state == ADD_SUM2:
                    s.add_sum_b3 <<= s.add_seg16[0:16]
                    s.add_sum_carry_q <<= s.add_seg16[16]
                    s.state <<= ADD_SUM3
                elif s.state == ADD_SUM3:
                    s.add_sum_b4 <<= s.add_seg8a[0:8]
                    s.add_sum_carry_q <<= s.add_seg8a[8]
                    s.state <<= ADD_SUM4
                elif s.state == ADD_SUM4:
                    # The carry out of bit 255 is dropped, as in the reference.
                    s.add_sum_b5 <<= s.add_seg8b[0:8]
                    s.state <<= ADD_SUM5
                elif s.state == ADD_SUM5:
                    s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0), s.add_sum_sign,
                                                s.add_sum, s.add_round_scale)
                    s.state <<= PACK_IN
                elif s.state == MUL_PRODUCT:
                    s.mul_fma <<= 0
                    s.mul_accum_lo <<= 0
                    s.mul_accum_hi <<= 0
                    s.mul_a_index <<= 0
                    s.mul_b_index <<= 0
                    if s.mul_special_q_comb:
                        s.computed <<= Intermediate(s.mul_special_q_comb,
                                                    s.mul_special_value_q_comb,
                                                    s.mul_special_flags_q_comb,
                                                    s.mul_sign, Bits256(0), s.mul_scale)
                        s.state <<= PACK_IN
                    else:
                        s.state <<= MUL_TERM
                elif s.state == MUL_TERM:
                    s.mul_term_q <<= s.mul_term
                    s.state <<= MUL_SHIFT
                elif s.state == MUL_SHIFT:
                    s.mul_term_shifted_q <<= s.mul_term_shifted[0:106]
                    s.mul_term_hi_q <<= s.mul_term_shifted_hi
                    s.state <<= MUL_ACC_LO
                elif s.state == MUL_ACC_LO:
                    s.mul_accum_lo <<= s.mul_low_sum[0:53]
                    s.mul_carry_q <<= s.mul_low_sum[53]
                    s.state <<= MUL_ACC_HI
                elif s.state == MUL_ACC_HI:
                    if s.mul_carry_q:
                        s.mul_accum_hi <<= s.mul_accum_hi + s.mul_term_hi_q + Bits53(1)
                    else:
                        s.mul_accum_hi <<= s.mul_accum_hi + s.mul_term_hi_q
                    if (s.mul_a_index == 3) & (s.mul_b_index == 3):
                        s.state <<= MUL_DONE
                    elif s.mul_b_index != 3:
                        s.state <<= MUL_TERM
                        s.mul_b_index <<= s.mul_b_index + Bits2(1)
                    else:
                        s.state <<= MUL_TERM
                        s.mul_b_index <<= 0
                        s.mul_a_index <<= s.mul_a_index + Bits2(1)
                elif s.state == MUL_DONE:
                    if s.mul_fma:
                        s.fma_product_value <<= s.mul_accum
                        s.state <<= FMA_SPECIAL
                    else:
                        s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0), s.mul_sign,
                                                    zext(s.mul_accum, 256), s.mul_scale)
                        s.state <<= PACK_IN
                elif s.state == FMA_PRODUCT:
                    s.mul_fma <<= 1
                    s.mul_accum_lo <<= 0
                    s.mul_accum_hi <<= 0
                    s.mul_a_index <<= 0
                    s.mul_b_index <<= 0
                    if s.fma_special_q_comb:
                        s.computed <<= Intermediate(Bits1(1), s.fma_special_value_q_comb,
                                                    s.fma_special_flags_q_comb, Bits1(0),
                                                    Bits256(0), Bits32(0))
                        s.state <<= PACK_IN
                    else:
                        s.state <<= MUL_TERM
                elif s.state == FMA_SPECIAL:
                    s.fma_product_scale_q <<= s.fma_product_scale
                    s.fma_c_scale_q <<= s.fma_c_scale
                    s.fma_product_sign_q <<= s.fma_product_sign
                    s.fma_c_sign_q <<= s.fma_c_sign
                    s.fma_round_scale_q <<= s.fma_round_scale
                    s.state <<= FMA_SCALE0
                elif s.state == FMA_SCALE0:
                    s.fma_common_scale_q <<= s.fma_common_scale
                    s.state <<= FMA_SCALE1
                elif s.state == FMA_SCALE1:
                    s.fma_align_amt_p <<= s.fma_common_scale_q - s.fma_product_scale_q
                    s.fma_align_amt_c <<= s.fma_common_scale_q - s.fma_c_scale_q
                    s.state <<= FMA_ALIGN_P
                elif s.state == FMA_ALIGN_P:
                    s.fma_product_mag <<= s.fma_product_aligned
                    s.state <<= FMA_ALIGN_C
                elif s.state == FMA_ALIGN_C:
                    s.fma_c_mag <<= s.fma_c_aligned
                    s.state <<= FMA_CMP
                elif s.state == FMA_CMP:
                    if s.fma_product_sign_q == s.fma_c_sign_q:
                        s.fma_sum_sel_q <<= 0
                    elif s.fma_product_mag >= s.fma_c_mag:
                        s.fma_sum_sel_q <<= 1
                    else:
                        s.fma_sum_sel_q <<= 2
                    s.state <<= FMA_SUM0
                elif s.state == FMA_SUM0:
                    s.fma_sum_b0 <<= s.fma_sum_lo[0:128]
                    s.fma_sum_carry_q <<= s.fma_sum_lo[128]
                    s.fma_sum_q_eq_zero <<= s.fma_product_mag == s.fma_c_mag
                    s.state <<= FMA_SUM1
                elif s.state == FMA_SUM1:
                    s.fma_sum_b1 <<= s.fma_seg64[0:64]
                    s.fma_sum_b2 <<= s.fma_seg32[0:32]
                    s.fma_sum_carry_q <<= s.fma_seg32[32]
                    s.state <<= FMA_SUM2
                elif s.state == FMA_SUM2:
                    s.fma_sum_b3 <<= s.fma_seg16[0:16]
                    s.fma_sum_carry_q <<= s.fma_seg16[16]
                    s.state <<= FMA_SUM3
                elif s.state == FMA_SUM3:
                    s.fma_sum_b4 <<= s.fma_seg8a[0:8]
                    s.fma_sum_carry_q <<= s.fma_seg8a[8]
                    s.state <<= FMA_SUM4
                elif s.state == FMA_SUM4:
                    # The carry out of bit 255 is dropped, as in the reference.
                    s.fma_sum_b5 <<= s.fma_seg8b[0:8]
                    s.state <<= FMA_SUM5
                elif s.state == FMA_SUM5:
                    s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0), s.fma_sum_sign,
                                                s.fma_sum, s.fma_round_scale_q)
                    s.state <<= PACK_IN
                elif s.state == CVT_PREP:
                    s.cvt_magnitude <<= s.cvt_prep_magnitude
                    s.cvt_scale <<= s.cvt_prep_scale
                    s.cvt_invalid <<= s.cvt_prep_invalid
                    s.cvt_sign_q <<= s.cvt_prep_sign
                    s.cvt_integer_mag_lo <<= 0
                    s.cvt_integer_mag_hi <<= 0
                    s.cvt_shift <<= 0
                    s.cvt_guard <<= 0
                    s.cvt_sticky <<= 0
                    s.cvt_inexact <<= 0
                    if s.op == 8:
                        if s.cvt_prep_direct:
                            s.computed <<= Intermediate(Bits1(1), s.cvt_direct_value,
                                                        s.cvt_prep_direct_flags, s.a.sign,
                                                        Bits256(0), Bits32(0))
                        else:
                            s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0),
                                                        s.cvt_prep_sign, s.cvt_prep_magnitude,
                                                        s.cvt_prep_scale)
                        s.state <<= PACK_IN
                    elif s.op == 26:
                        s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0),
                                                    s.cvt_prep_sign, s.cvt_prep_magnitude,
                                                    s.cvt_prep_scale)
                        s.state <<= PACK_IN
                    else:
                        s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0),
                                                    s.cvt_prep_sign, s.cvt_prep_magnitude,
                                                    s.cvt_prep_scale)
                        s.state <<= CVT_SHIFT
                elif s.state == CVT_SHIFT:
                    if (~s.cvt_invalid) & (~s.a.zero):
                        if (s.cvt_scale ^ SIGN32) >= (Bits32(256) ^ SIGN32):
                            s.cvt_invalid <<= 1
                            s.cvt_integer_mag_lo <<= 0
                            s.cvt_integer_mag_hi <<= 0
                            s.cvt_shift <<= 0
                        else:
                            s.cvt_integer_mag_lo <<= s.cvt_shifted_comb[0:32]
                            s.cvt_integer_mag_hi <<= s.cvt_shifted_comb[32:256]
                            s.cvt_shift <<= s.cvt_shift_comb
                    else:
                        s.cvt_integer_mag_lo <<= 0
                        s.cvt_integer_mag_hi <<= 0
                        s.cvt_shift <<= 0
                    s.state <<= CVT_GS
                elif s.state == CVT_GS:
                    s.cvt_guard <<= s.cvt_guard_comb
                    s.cvt_sticky <<= s.cvt_sticky_comb
                    s.cvt_inexact <<= s.cvt_guard_comb | s.cvt_sticky_comb
                    s.state <<= CVT_RND
                elif s.state == CVT_RND:
                    s.cvt_increment_q <<= s.cvt_increment_comb
                    if s.cvt_increment_comb:
                        s.cvt_integer_mag_lo <<= s.cvt_integer_mag_lo + Bits32(1)
                    s.state <<= CVT_RND_HI
                elif s.state == CVT_RND_HI:
                    if s.cvt_carry_lo:
                        s.cvt_integer_mag_hi <<= s.cvt_integer_mag_hi + Bits224(1)
                    s.state <<= CVT_LIMIT
                elif s.state == CVT_LIMIT:
                    s.computed <<= Intermediate(Bits1(1), s.cvt_final_value, s.cvt_final_flags,
                                                s.a.sign, Bits256(0), Bits32(0))
                    s.state <<= PACK_IN
                elif s.state == DIV_PRESPEC0:
                    if s.immediate:
                        s.div_spec_q <<= 1
                        s.div_spec_value_q <<= s.prepared
                        s.div_spec_flags_q <<= s.pf
                        s.state <<= DIV_PRESPEC1
                    else:
                        s.div_spec_q <<= 0
                        s.div_spec_value_q <<= 0
                        s.div_spec_flags_q <<= 0
                        s.state <<= DIV_START
                elif s.state == DIV_PRESPEC1:
                    s.computed <<= Intermediate(s.div_spec_q, s.div_spec_value_q,
                                                s.div_spec_flags_q, Bits1(0), Bits256(0), Bits32(0))
                    s.state <<= PACK_IN
                elif s.state == DIV_START:
                    if s.iter_ready:
                        s.state <<= ITERATE
                elif s.state == ITERATE:
                    if s.iter_valid:
                        s.computed <<= Intermediate(Bits1(0), Bits64(0), Bits5(0), s.iter_sign,
                                                    s.iter_magnitude, s.iter_scale)
                        s.state <<= PACK_IN
                elif s.state == PACK_IN:
                    s.pack_direct <<= s.computed.direct
                    s.pack_value <<= s.computed.value
                    s.pack_flags <<= s.computed.flags
                    s.pack_sign <<= s.computed.sign
                    s.pack_magnitude <<= s.computed.magnitude
                    s.pack_scale <<= s.computed.scale
                    s.state <<= PACK_LOD
                elif s.state == PACK_LOD:
                    s.pack0_msb_q <<= s.pack0_msb
                    s.state <<= PACK_EXP
                elif s.state == PACK_EXP:
                    s.pack_exponent <<= s.pack_emin if s.pack_magnitude == 0 else s.pack0_exponent_comb
                    s.state <<= PACK_S0
                elif s.state == PACK_S0:
                    s.pack0_target_scale_q <<= s.pack0_target_scale
                    s.state <<= PACK_SHIFT
                elif s.state == PACK_SHIFT:
                    if s.pack_magnitude == 0:
                        s.pack_exponent <<= s.pack_emin
                        s.pack_shift_right <<= 1
                        s.pack_shift_remaining <<= 0
                        s.pack_shift_wide <<= 0
                        s.pack_shift_exact <<= 0
                    else:
                        s.pack_shift_right <<= (s.pack0_signed_shift ^ SIGN32) >= SIGN32
                        # Amounts of 256 or more cannot be produced by the eight
                        # binary stages, so none of them runs; PACK_S2 resolves
                        # those cases from the unshifted magnitude.
                        s.pack_shift_remaining <<= Bits32(0) if s.pack_shift_amount >= 256 \
                            else s.pack_shift_amount
                        s.pack_shift_wide <<= (Bits32(256) ^ SIGN32) < (s.pack0_signed_shift ^ SIGN32)
                        s.pack_shift_exact <<= s.pack_shift_amount == Bits32(256)
                    s.pack_shifted <<= s.pack_magnitude
                    s.pack_guard <<= 0
                    s.pack_sticky_q <<= 0
                    s.state <<= PACK_SHIFT_1
                elif s.state == PACK_SHIFT_1:
                    if s.pack_shift_remaining[0]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[0]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard
                            s.pack_shifted <<= s.pack_shifted >> 1
                        else:
                            s.pack_shifted <<= s.pack_shifted << 1
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xfffffffe)
                    s.state <<= PACK_SHIFT_2
                elif s.state == PACK_SHIFT_2:
                    if s.pack_shift_remaining[1]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[1]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:1] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 2
                        else:
                            s.pack_shifted <<= s.pack_shifted << 2
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xfffffffd)
                    s.state <<= PACK_SHIFT_4
                elif s.state == PACK_SHIFT_4:
                    if s.pack_shift_remaining[2]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[3]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:3] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 4
                        else:
                            s.pack_shifted <<= s.pack_shifted << 4
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xfffffffb)
                    s.state <<= PACK_SHIFT_8
                elif s.state == PACK_SHIFT_8:
                    if s.pack_shift_remaining[3]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[7]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:7] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 8
                        else:
                            s.pack_shifted <<= s.pack_shifted << 8
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xfffffff7)
                    s.state <<= PACK_SHIFT_16
                elif s.state == PACK_SHIFT_16:
                    if s.pack_shift_remaining[4]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[15]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:15] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 16
                        else:
                            s.pack_shifted <<= s.pack_shifted << 16
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xffffffef)
                    s.state <<= PACK_SHIFT_32
                elif s.state == PACK_SHIFT_32:
                    if s.pack_shift_remaining[5]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[31]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:31] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 32
                        else:
                            s.pack_shifted <<= s.pack_shifted << 32
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xffffffdf)
                    s.state <<= PACK_SHIFT_64
                elif s.state == PACK_SHIFT_64:
                    if s.pack_shift_remaining[6]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[63]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:63] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 64
                        else:
                            s.pack_shifted <<= s.pack_shifted << 64
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xffffffbf)
                    s.state <<= PACK_SHIFT_128
                elif s.state == PACK_SHIFT_128:
                    if s.pack_shift_remaining[7]:
                        if s.pack_shift_right:
                            s.pack_guard <<= s.pack_shifted[127]
                            s.pack_sticky_q <<= s.pack_sticky_q | s.pack_guard \
                                | zext(s.pack_shifted[0:127] != 0, 1)
                            s.pack_shifted <<= s.pack_shifted >> 128
                        else:
                            s.pack_shifted <<= s.pack_shifted << 128
                        s.pack_shift_remaining <<= s.pack_shift_remaining & Bits32(0xffffff7f)
                    s.state <<= PACK_S2
                elif s.state == PACK_S2:
                    # |target_scale - scale| >= 256 leaves nothing but sticky
                    # information, exactly as the single-cycle packer saw it.
                    if s.pack_shift_wide:
                        s.pack_rounded_lo <<= 0
                        s.pack_rounded_hi <<= 0
                        if s.pack_shift_right & s.pack_shift_exact:
                            s.pack_guard <<= s.pack_shifted[255]
                            s.pack_sticky_q <<= zext(s.pack_shifted[0:255] != 0, 1)
                        elif s.pack_shift_right:
                            s.pack_guard <<= 0
                            s.pack_sticky_q <<= zext(s.pack_shifted != 0, 1)
                        else:
                            s.pack_guard <<= 0
                            s.pack_sticky_q <<= 0
                    else:
                        s.pack_rounded_lo <<= s.pack_shifted[0:32]
                        s.pack_rounded_hi <<= s.pack_shifted[32:256]
                    s.state <<= PACK_S3
                elif s.state == PACK_S3:
                    if s.pack3_increment:
                        s.pack_rounded_lo <<= s.pack_rounded_lo + Bits32(1)
                    s.pack_inexact <<= s.pack_guard | s.pack_sticky_q
                    s.pack_increment_q <<= s.pack3_increment
                    s.state <<= PACK_S3_HIGH
                elif s.state == PACK_S3_HIGH:
                    if s.pack_increment_q & (s.pack_rounded_lo == 0):
                        s.pack_rounded_hi <<= concat(s.pack_rounded_hi[32:224],
                                                     s.pack_rounded_hi[0:32] + Bits32(1))
                    s.state <<= PACK_S4
                elif s.state == PACK_S4:
                    s.pack_rounded_lo <<= s.pack4_rounded[0:32]
                    s.pack_rounded_hi <<= s.pack4_rounded[32:256]
                    s.pack_exponent <<= s.pack4_exponent
                    s.state <<= PACK_S5
                elif s.state == PACK_S5:
                    s.sn_fflags <<= s.packed_result[64:69]
                    s.sn_result <<= s.packed_result[0:64]
                    s.state <<= RESPONSE
                elif s.state == RESPONSE:
                    if s.sn_valid:
                        s.state <<= IDLE
                else:
                    s.state <<= IDLE
