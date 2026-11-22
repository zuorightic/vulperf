"""Cycle-accurate, synthesizable PyMTL counterpart of svsrcnew/MDU.sv.

The reference splits every wide computation into one shallow step per clock
edge: a 64x64 multiply becomes sixteen 16x16 partial products accumulated in
three states each, and the restoring division runs one bit per cycle.  The
state sequence, register boundaries and port protocol below mirror that RTL
statement by statement.

The single in-flight protocol is unchanged: a request is accepted only in
``IDLE`` while ``s1_ready`` is high, ``sn_ready`` marks a stored response that
``sn_valid`` consumes, and ``sn_result``/``busy`` hold their value under
backpressure.
"""

from pymtl3 import (
    Bits1, Bits2, Bits3, Bits4, Bits6, Bits7, Bits16, Bits32, Bits64, Bits65,
    Bits128, Component, InPort, OutPort, Wire, bitstruct, concat, sext, update,
    update_ff, zext,
)


@bitstruct
class DivWork:
    dividend: Bits64
    divisor: Bits65
    remainder: Bits65
    quotient: Bits64


# State encoding of the reference state_t enumeration.
IDLE, PREP, MUL_TERM, MUL_SHIFT, MUL_ACC, MUL_FINISH, DIV_RUN, DIV_FINISH, \
    RESULT, RESPONSE = range(10)


class MDU(Component):
    def construct(s):
        s.rstn = InPort()
        s.s1_valid = InPort()
        s.s1_ready = OutPort()
        s.s1_op = InPort(Bits4)
        s.s1_word = InPort()
        s.s1_lhs = InPort(Bits64)
        s.s1_rhs = InPort(Bits64)
        s.sn_valid = InPort()
        s.sn_ready = OutPort()
        s.sn_result = OutPort(Bits64)
        s.busy = OutPort()
        s.remaining = OutPort(Bits6)

        s.state = Wire(Bits4)
        s.op_q = Wire(Bits4)
        s.word_q = Wire()
        s.multiply = Wire()
        s.negative_q = Wire()
        s.dividend_negative_q = Wire()
        s.zero_q = Wire()
        s.groups = Wire(Bits6)
        s.lhs_q = Wire(Bits64)
        s.rhs_q = Wire(Bits64)
        s.original = Wire(Bits64)
        s.lhs_mag = Wire(Bits64)
        s.rhs_mag = Wire(Bits64)
        s.mul_a_index = Wire(Bits2)
        s.mul_b_index = Wire(Bits2)
        s.product = Wire(Bits128)
        s.mul_term = Wire(Bits32)
        s.mul_term_q = Wire(Bits32)
        s.mul_partial = Wire(Bits128)
        s.mul_partial_q = Wire(Bits128)
        s.mul_shift_words = Wire(Bits3)
        s.div_work = Wire(DivWork)
        s.div_next = Wire(DivWork)
        s.selected = Wire(Bits64)
        s.selected_sext = Wire(Bits64)

        # Input-side operand prep (IDLE), registered copies of it (PREP).
        s.input_mul = Wire()
        s.lhs_signed = Wire()
        s.rhs_signed = Wire()
        s.lhs_neg = Wire()
        s.rhs_neg = Wire()
        s.mask = Wire(Bits64)
        s.lhs_bits = Wire(Bits64)
        s.rhs_bits = Wire(Bits64)
        s.prep_lhs_signed = Wire()
        s.prep_rhs_signed = Wire()
        s.prep_lhs_neg = Wire()
        s.prep_rhs_neg = Wire()
        s.prep_mask = Wire(Bits64)
        s.prep_lhs_bits = Wire(Bits64)
        s.prep_rhs_bits = Wire(Bits64)
        s.prep_lhs_mag = Wire(Bits64)
        s.prep_rhs_mag = Wire(Bits64)

        @update
        def input_operands():
            s.input_mul @= (s.s1_op >= 1) & (s.s1_op <= 4)
            if s.input_mul:
                s.lhs_signed @= ~s.s1_word & ((s.s1_op == 2) | (s.s1_op == 3))
                s.rhs_signed @= ~s.s1_word & (s.s1_op == 2)
            else:
                s.lhs_signed @= (s.s1_op == 5) | (s.s1_op == 7)
                s.rhs_signed @= (s.s1_op == 5) | (s.s1_op == 7)
            s.mask @= Bits64(0xffffffff) if s.s1_word else Bits64(0xffffffffffffffff)
            s.lhs_bits @= s.s1_lhs & s.mask
            s.rhs_bits @= s.s1_rhs & s.mask
            s.lhs_neg @= s.lhs_signed & (s.lhs_bits[31] if s.s1_word else s.lhs_bits[63])
            s.rhs_neg @= s.rhs_signed & (s.rhs_bits[31] if s.s1_word else s.rhs_bits[63])

        @update
        def prepare_operands():
            s.prep_mask @= Bits64(0xffffffff) if s.word_q else Bits64(0xffffffffffffffff)
            s.prep_lhs_bits @= s.lhs_q & s.prep_mask
            s.prep_rhs_bits @= s.rhs_q & s.prep_mask
            if s.multiply:
                s.prep_lhs_signed @= ~s.word_q & ((s.op_q == 2) | (s.op_q == 3))
                s.prep_rhs_signed @= ~s.word_q & (s.op_q == 2)
            else:
                s.prep_lhs_signed @= (s.op_q == 5) | (s.op_q == 7)
                s.prep_rhs_signed @= (s.op_q == 5) | (s.op_q == 7)
            s.prep_lhs_neg @= s.prep_lhs_signed & (s.prep_lhs_bits[31] if s.word_q else s.prep_lhs_bits[63])
            s.prep_rhs_neg @= s.prep_rhs_signed & (s.prep_rhs_bits[31] if s.word_q else s.prep_rhs_bits[63])
            s.prep_lhs_mag @= ((Bits64(0) - s.prep_lhs_bits) & s.prep_mask) if s.prep_lhs_neg else s.prep_lhs_bits
            s.prep_rhs_mag @= ((Bits64(0) - s.prep_rhs_bits) & s.prep_mask) if s.prep_rhs_neg else s.prep_rhs_bits

        @update
        def divide_step():
            # One restoring step: {remainder, dividend[63]} - divisor.
            trial = concat(s.div_work.remainder[0:64], s.div_work.dividend[63])
            s.div_next.dividend @= s.div_work.dividend << 1
            s.div_next.divisor @= s.div_work.divisor
            if trial >= s.div_work.divisor:
                s.div_next.remainder @= trial - s.div_work.divisor
                s.div_next.quotient @= (s.div_work.quotient << 1) | Bits64(1)
            else:
                s.div_next.remainder @= trial
                s.div_next.quotient @= s.div_work.quotient << 1

        @update
        def multiply_step():
            # One 16x16 chunk product; the 64x64 result is accumulated below.
            if s.mul_a_index == 0:
                lhs_chunk = s.lhs_mag[0:16]
            elif s.mul_a_index == 1:
                lhs_chunk = s.lhs_mag[16:32]
            elif s.mul_a_index == 2:
                lhs_chunk = s.lhs_mag[32:48]
            else:
                lhs_chunk = s.lhs_mag[48:64]
            if s.mul_b_index == 0:
                rhs_chunk = s.rhs_mag[0:16]
            elif s.mul_b_index == 1:
                rhs_chunk = s.rhs_mag[16:32]
            elif s.mul_b_index == 2:
                rhs_chunk = s.rhs_mag[32:48]
            else:
                rhs_chunk = s.rhs_mag[48:64]
            s.mul_term @= zext(lhs_chunk, 32) * zext(rhs_chunk, 32)
            s.mul_shift_words @= zext(s.mul_a_index, 3) + zext(s.mul_b_index, 3)
            shifted = zext(s.mul_term_q, 128)
            if s.mul_shift_words == 0:
                s.mul_partial @= shifted
            elif s.mul_shift_words == 1:
                s.mul_partial @= shifted << 16
            elif s.mul_shift_words == 2:
                s.mul_partial @= shifted << 32
            elif s.mul_shift_words == 3:
                s.mul_partial @= shifted << 48
            elif s.mul_shift_words == 4:
                s.mul_partial @= shifted << 64
            elif s.mul_shift_words == 5:
                s.mul_partial @= shifted << 80
            else:
                s.mul_partial @= shifted << 96

        @update
        def output_stage():
            s.selected_sext @= sext(s.selected[0:32], 64) if s.word_q else s.selected
            s.busy @= s.state != IDLE
            s.s1_ready @= s.state == IDLE
            s.sn_ready @= s.state == RESPONSE

        @update
        def timing_stage():
            # Debug/status output only; not part of the blocking protocol.
            # Exact cycles remaining until the stored response, saturating at
            # 63 because the reference finished in 32 cycles and this counter
            # is six bits wide.
            index = (zext(s.mul_a_index, 7) << 2) | zext(s.mul_b_index, 7)
            triple = (index << 1) + index
            if s.state == IDLE:
                count = Bits7(0)
            elif s.multiply:
                if s.state == PREP:
                    count = Bits7(52)
                elif s.state == MUL_TERM:
                    count = Bits7(51) - triple
                elif s.state == MUL_SHIFT:
                    count = Bits7(50) - triple
                elif s.state == MUL_ACC:
                    count = Bits7(49) - triple
                elif s.state == MUL_FINISH:
                    count = Bits7(3)
                elif s.state == RESULT:
                    count = Bits7(2)
                else:
                    count = Bits7(1)
            else:
                if s.state == PREP:
                    count = Bits7(67)
                elif s.state == DIV_RUN:
                    count = Bits7(4) + (Bits7(63) - zext(s.groups, 7))
                elif s.state == DIV_FINISH:
                    count = Bits7(3)
                elif s.state == RESULT:
                    count = Bits7(2)
                else:
                    count = Bits7(1)
            s.remaining @= Bits6(63) if count > 63 else count[0:6]

        @update_ff
        def registers():
            if ~s.rstn:
                s.state <<= IDLE
                s.op_q <<= 0
                s.word_q <<= 0
                s.multiply <<= 0
                s.negative_q <<= 0
                s.dividend_negative_q <<= 0
                s.zero_q <<= 0
                s.groups <<= 0
                s.lhs_q <<= 0
                s.rhs_q <<= 0
                s.original <<= 0
                s.lhs_mag <<= 0
                s.rhs_mag <<= 0
                s.mul_a_index <<= 0
                s.mul_b_index <<= 0
                s.product <<= 0
                s.mul_term_q <<= 0
                s.mul_partial_q <<= 0
                s.div_work <<= DivWork()
                s.selected <<= 0
                s.sn_result <<= 0
            else:
                if s.state == IDLE:
                    if s.s1_valid:
                        s.lhs_q <<= s.s1_lhs
                        s.rhs_q <<= s.s1_rhs
                        s.op_q <<= s.s1_op
                        s.word_q <<= s.s1_word
                        s.multiply <<= s.input_mul
                        s.state <<= PREP
                elif s.state == PREP:
                    s.lhs_mag <<= s.prep_lhs_mag
                    s.rhs_mag <<= s.prep_rhs_mag
                    s.negative_q <<= s.prep_lhs_neg ^ s.prep_rhs_neg
                    s.original <<= s.prep_lhs_bits
                    if s.multiply:
                        s.product <<= 0
                        s.mul_a_index <<= 0
                        s.mul_b_index <<= 0
                        s.state <<= MUL_TERM
                    else:
                        s.dividend_negative_q <<= s.prep_lhs_neg
                        s.zero_q <<= s.prep_rhs_bits == 0
                        s.div_work <<= DivWork(s.prep_lhs_mag, zext(s.prep_rhs_mag, 65),
                                               Bits65(0), Bits64(0))
                        s.groups <<= 0
                        s.state <<= DIV_RUN
                elif s.state == MUL_TERM:
                    s.mul_term_q <<= s.mul_term
                    s.state <<= MUL_SHIFT
                elif s.state == MUL_SHIFT:
                    s.mul_partial_q <<= s.mul_partial
                    s.state <<= MUL_ACC
                elif s.state == MUL_ACC:
                    s.product <<= s.product + s.mul_partial_q
                    if (s.mul_a_index == 3) & (s.mul_b_index == 3):
                        s.state <<= MUL_FINISH
                    else:
                        s.state <<= MUL_TERM
                    if s.mul_b_index != 3:
                        s.mul_b_index <<= s.mul_b_index + Bits2(1)
                    elif (s.mul_a_index != 3) | (s.mul_b_index != 3):
                        s.mul_b_index <<= 0
                        s.mul_a_index <<= s.mul_a_index + Bits2(1)
                elif s.state == MUL_FINISH:
                    if (s.op_q == 1) | s.word_q:
                        s.selected <<= (Bits64(0) - s.product[0:64]) if s.negative_q else s.product[0:64]
                    else:
                        s.selected <<= (Bits64(0) - s.product[64:128] - zext(s.product[0:64] != 0, 64)) \
                            if s.negative_q else s.product[64:128]
                    s.state <<= RESULT
                elif s.state == DIV_RUN:
                    s.div_work <<= s.div_next
                    s.groups <<= s.groups + Bits6(1)
                    if s.groups == 63:
                        s.state <<= DIV_FINISH
                elif s.state == DIV_FINISH:
                    if (s.op_q == 7) | (s.op_q == 8):
                        if s.dividend_negative_q:
                            s.selected <<= Bits64(0) - s.div_work.remainder[0:64]
                        else:
                            s.selected <<= s.div_work.remainder[0:64]
                    else:
                        if s.negative_q:
                            s.selected <<= Bits64(0) - s.div_work.quotient
                        else:
                            s.selected <<= s.div_work.quotient
                    if s.zero_q:
                        if (s.op_q == 7) | (s.op_q == 8):
                            s.selected <<= s.original
                        else:
                            s.selected <<= Bits64(0xffffffffffffffff)
                    s.state <<= RESULT
                elif s.state == RESULT:
                    s.sn_result <<= s.selected_sext
                    s.state <<= RESPONSE
                elif s.state == RESPONSE:
                    if s.sn_valid:
                        s.state <<= IDLE
                else:
                    s.state <<= IDLE
