"""64 real restoring-division / digit-by-digit square-root iterations."""
from pymtl3 import *

Bits256 = mk_bits(256)


class FPDivSqrt(Component):
    def construct(s):
        s.rstn = InPort()
        s.req_valid = InPort()
        s.req_ready = OutPort()
        s.req_sqrt = InPort()
        s.req_sign = InPort()
        s.req_significand_a = InPort(Bits64)
        s.req_significand_b = InPort(Bits64)
        s.req_scale = InPort(Bits32)
        s.resp_valid = OutPort()
        s.resp_ready = InPort()
        s.resp_sign = OutPort()
        s.resp_magnitude = OutPort(Bits256)
        s.resp_scale = OutPort(Bits32)
        s.busy = OutPort()
        s.sqrt_q = Wire()
        s.sign_q = Wire()
        s.scale_q = Wire(Bits32)
        s.iteration_q = Wire(Bits7)
        s.div_divisor_q = Wire(Bits65)
        s.div_remainder_q = Wire(Bits65)
        s.div_quotient_q = Wire(Bits128)
        s.sqrt_radicand_q = Wire(Bits128)
        s.sqrt_remainder_q = Wire(mk_bits(130))
        s.sqrt_root_q = Wire(Bits64)
        s.div_r = Wire(Bits65)
        s.div_q = Wire(Bits128)
        s.sqrt_rad = Wire(Bits128)
        s.sqrt_rem = Wire(mk_bits(130))
        s.sqrt_trial = Wire(mk_bits(130))
        s.sqrt_root = Wire(Bits64)
        s.adjusted_scale = Wire(Bits32)

        @update
        def step():
            s.req_ready @= ~s.busy
            s.resp_valid @= s.busy & (s.iteration_q == 64)
            s.resp_sign @= s.sign_q
            s.resp_scale @= s.scale_q
            s.div_r @= s.div_remainder_q << 1
            s.div_q @= s.div_quotient_q << 1
            if s.div_r >= s.div_divisor_q:
                s.div_r @= s.div_r - s.div_divisor_q
                s.div_q @= s.div_q | Bits128(1)
            s.sqrt_rad @= s.sqrt_radicand_q << 2
            s.sqrt_rem @= (s.sqrt_remainder_q << 2) | zext(s.sqrt_radicand_q[126:128], 130)
            s.sqrt_trial @= (zext(s.sqrt_root_q, 130) << 2) | 1
            s.sqrt_root @= s.sqrt_root_q << 1
            if s.sqrt_rem >= s.sqrt_trial:
                s.sqrt_rem @= s.sqrt_rem - s.sqrt_trial
                s.sqrt_root @= s.sqrt_root | Bits64(1)
            s.adjusted_scale @= s.req_scale - Bits32(1) if s.req_scale[0] else s.req_scale
            if s.sqrt_q:
                s.resp_magnitude @= zext(s.sqrt_root_q, 256) | zext(s.sqrt_remainder_q != 0, 256)
            else:
                s.resp_magnitude @= zext(s.div_quotient_q, 256) | zext(s.div_remainder_q != 0, 256)

        @update_ff
        def registers():
            if ~s.rstn:
                s.busy <<= 0
                s.sqrt_q <<= 0
                s.sign_q <<= 0
                s.scale_q <<= 0
                s.iteration_q <<= 0
                s.div_divisor_q <<= 0
                s.div_remainder_q <<= 0
                s.div_quotient_q <<= 0
                s.sqrt_radicand_q <<= 0
                s.sqrt_remainder_q <<= 0
                s.sqrt_root_q <<= 0
            elif s.resp_valid & s.resp_ready:
                s.busy <<= 0
            elif s.busy & (s.iteration_q < 64):
                s.iteration_q <<= s.iteration_q + Bits7(1)
                if s.sqrt_q:
                    s.sqrt_radicand_q <<= s.sqrt_rad
                    s.sqrt_remainder_q <<= s.sqrt_rem
                    s.sqrt_root_q <<= s.sqrt_root
                else:
                    s.div_remainder_q <<= s.div_r
                    s.div_quotient_q <<= s.div_q
            elif s.req_valid & s.req_ready:
                s.busy <<= 1
                s.sqrt_q <<= s.req_sqrt
                s.sign_q <<= s.req_sign
                s.iteration_q <<= 0
                if s.req_sqrt:
                    s.sqrt_radicand_q <<= zext(s.req_significand_a, 128) << (Bits128(65) if s.req_scale[0] else Bits128(64))
                    s.sqrt_remainder_q <<= 0
                    s.sqrt_root_q <<= 0
                    # Arithmetic shift of the two's-complement scale.
                    s.scale_q <<= concat(s.adjusted_scale[31], s.adjusted_scale[1:32]) - Bits32(32)
                else:
                    s.div_divisor_q <<= zext(s.req_significand_b, 65)
                    s.div_remainder_q <<= (zext(s.req_significand_a, 65) - zext(s.req_significand_b, 65)) if s.req_significand_a >= s.req_significand_b else zext(s.req_significand_a, 65)
                    s.div_quotient_q <<= zext(s.req_significand_a >= s.req_significand_b, 128)
                    s.scale_q <<= s.req_scale - Bits32(64)
