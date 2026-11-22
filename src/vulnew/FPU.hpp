#pragma once
#include <defhelper.hpp>
#include "header.hpp"

INTERFACE() {
    SERVICE(s1input, handshake=1, ARG(uint32_t) inst, ARG(uint64_t) rs1,
        ARG(uint64_t) rs2, ARG(uint64_t) rs3, ARG(uint8_t) frm);
    SERVICE(sNoutput, handshake=1, RESP(uint64_t) result, RESP(uint8_t) fflags);
}

HELPER() {
enum FpuState : uint8_t {
    FPU_IDLE = 0, FPU_COMPUTE = 1, FPU_ARITH_WAIT = 2,
    FPU_CVT_PREP = 32, FPU_CVT_SHIFT = 33, FPU_CVT_GS = 34, FPU_CVT_RND = 35,
    FPU_CVT_RND_HI = 36, FPU_CVT_LIMIT = 37,
    FPU_DIV_PRESPEC0 = 38, FPU_DIV_PRESPEC1 = 39, FPU_DIV_START = 40,
    FPU_PACK_IN = 41, FPU_PACK_LOD = 42, FPU_PACK_EXP = 43,
    FPU_PACK_S0 = 44, FPU_PACK_SHIFT = 45,
    FPU_PACK_SHIFT_1 = 46, FPU_PACK_SHIFT_2 = 47, FPU_PACK_SHIFT_4 = 48,
    FPU_PACK_SHIFT_8 = 49, FPU_PACK_SHIFT_16 = 50, FPU_PACK_SHIFT_32 = 51,
    FPU_PACK_SHIFT_64 = 52, FPU_PACK_SHIFT_128 = 53,
    FPU_PACK_S2 = 54, FPU_PACK_S3 = 55, FPU_PACK_S3_HIGH = 56, FPU_PACK_S4 = 57,
    FPU_PACK_S5 = 58, FPU_RESPONSE = 59, FPU_ITERATE = 60
};

// Non-arithmetic, non-convert remainder (fsgnj/fminmax/compare/classify/move).
inline FpuArithResult fpu_misc_calc(const FpuUnpacked &a, const FpuUnpacked &b,
                                    uint8_t op, uint8_t funct3, uint64_t rs1,
                                    bool is_double) {
    FpuArithResult r;
    r.direct = true;
    r.sign = false;
    r.magnitude = 0;
    r.scale = 0;
    uint64_t sign_mask = is_double ? 0x8000000000000000ULL : 0x0000000080000000ULL;
    if (op == 4U) {
        uint64_t chosen_sign = (funct3 == 0U) ? (b.sign ? sign_mask : 0ULL) :
                               ((funct3 == 1U) ? ((b.raw & sign_mask) ^ sign_mask) :
                                                 ((a.raw ^ b.raw) & sign_mask));
        uint64_t value = (a.raw & ~sign_mask) | chosen_sign;
        if (!is_double) value |= 0xffffffff00000000ULL;
        r.value = value;
        r.flags = 0U;
        return r;
    }
    if (op == 5U) {
        FpuResult m = fpu_minmax(a, b, funct3 == 1U, is_double);
        r.value = m.value;
        r.flags = m.flags;
        return r;
    }
    if (op == 0x14U) {
        FpuResult c = fpu_compare(a, b, funct3, is_double);
        r.value = c.value;
        r.flags = c.flags;
        return r;
    }
    if (op == 0x1cU) {
        r.value = (funct3 == 1U) ? static_cast<uint64_t>(fpu_classify(a))
                                 : (is_double ? rs1
                                              : (((rs1 & 0x80000000ULL) != 0ULL)
                                                     ? (rs1 | 0xffffffff00000000ULL)
                                                     : (rs1 & 0xffffffffULL)));
        r.flags = 0U;
        return r;
    }
    if (op == 0x1eU) {
        r.value = is_double ? rs1 : (0xffffffff00000000ULL | (rs1 & 0xffffffffULL));
        r.flags = 0U;
        return r;
    }
    // Any other operation is illegal; the reference misc_calc leaves its
    // canonical-NaN / NV defaults in that case.
    r.value = fpu_canonical_nan(is_double);
    r.flags = static_cast<uint8_t>(FP_FFLAG_NV);
    return r;
}
}

// Stage 2 carries an unrounded magnitude/scale to the shared multi-cycle
// packer; integer/special results bypass floating-point packing (direct).
CHILD_INSTANCE(FPUArithmetic, arithmetic);
USE_CHILD_SERVICE(arithmetic, arith_in, arithmetic_input, ARG(FpuArithRequest) request);
USE_CHILD_SERVICE(arithmetic, arith_out, arithmetic_output, RESP(FpuArithResult) result);

CHILD_INSTANCE(FPDivSqrt, iterative_divsqrt);
USE_CHILD_SERVICE(iterative_divsqrt, s1input, iterative_input,
    ARG(bool) square_root, ARG(bool) sign, ARG(Int<64>) significand_a,
    ARG(Int<64>) significand_b, ARG(int32_t) scale);
USE_CHILD_SERVICE(iterative_divsqrt, sNoutput, iterative_output,
    RESP(bool) sign, RESP(Int<256>) magnitude, RESP(int32_t) scale);

REGISTER(state, uint8_t) { state = FPU_IDLE; }
REGISTER(inst_q, uint32_t) { inst_q = 0; }
REGISTER(x_q, uint64_t) { x_q = 0; }
REGISTER(d_q, bool) { d_q = false; }
// Rounding mode is 0..7; flags are the five RISC-V FP exception bits.
REGISTER(rm_q, Int<3>) { rm_q = 0; }
REGISTER(operand_a, FpuUnpacked) { operand_a = fpu_unpack(0, true); }
REGISTER(operand_b, FpuUnpacked) { operand_b = fpu_unpack(0, true); }
REGISTER(operand_c, FpuUnpacked) { operand_c = fpu_unpack(0, true); }
REGISTER(computed, FpuArithResult) {
    computed.direct = true;
    computed.value = 0;
    computed.flags = 0;
    computed.sign = false;
    computed.magnitude = 0;
    computed.scale = 0;
}
REGISTER(sn_result, uint64_t) { sn_result = 0; }
REGISTER(sn_fflags, Int<5>) { sn_fflags = 0; }

REGISTER(div_spec_q, bool) { div_spec_q = false; }
REGISTER(div_spec_value_q, uint64_t) { div_spec_value_q = 0; }
REGISTER(div_spec_flags_q, Int<5>) { div_spec_flags_q = 0; }

REGISTER(cvt_magnitude, Int<256>) { cvt_magnitude = 0; }
REGISTER(cvt_scale, int32_t) { cvt_scale = 0; }
REGISTER(cvt_integer_mag, Int<256>) { cvt_integer_mag = 0; }
REGISTER(cvt_shift, int32_t) { cvt_shift = 0; }
REGISTER(cvt_invalid, bool) { cvt_invalid = false; }
REGISTER(cvt_guard, bool) { cvt_guard = false; }
REGISTER(cvt_sticky, bool) { cvt_sticky = false; }
REGISTER(cvt_inexact, bool) { cvt_inexact = false; }
REGISTER(cvt_sign_q, bool) { cvt_sign_q = false; }
REGISTER(cvt_increment_q, bool) { cvt_increment_q = false; }

REGISTER(pack_direct, bool) { pack_direct = false; }
REGISTER(pack_value, uint64_t) { pack_value = 0; }
REGISTER(pack_flags, Int<5>) { pack_flags = 0; }
REGISTER(pack_sign, bool) { pack_sign = false; }
REGISTER(pack_scale, int32_t) { pack_scale = 0; }
REGISTER(pack_magnitude, Int<256>) { pack_magnitude = 0; }
REGISTER(pack_shifted, Int<256>) { pack_shifted = 0; }
REGISTER(pack_rounded, Int<256>) { pack_rounded = 0; }
REGISTER(pack_exponent, int32_t) { pack_exponent = 0; }
REGISTER(pack_shift_right, bool) { pack_shift_right = false; }
REGISTER(pack_shift_wide, bool) { pack_shift_wide = false; }
REGISTER(pack_shift_exact, bool) { pack_shift_exact = false; }
// Holds 0..255: the packer peels at most 255 bits off before PACK_S2.
REGISTER(pack_shift_remaining, Int<8>) { pack_shift_remaining = 0; }
REGISTER(pack_guard, bool) { pack_guard = false; }
REGISTER(pack_sticky_q, bool) { pack_sticky_q = false; }
REGISTER(pack_inexact, bool) { pack_inexact = false; }
REGISTER(pack_increment_q, bool) { pack_increment_q = false; }
// Leading-one index of a 256 bit magnitude: 0..255.
REGISTER(pack_msb_q, Int<8>) { pack_msb_q = 0; }
REGISTER(pack_target_scale_q, int32_t) { pack_target_scale_q = 0; }

QUERY(busy_status, bool) { return state != FPU_IDLE; }

SERVICE(s1input, handshake=1, ready=(state == FPU_IDLE), ARG(uint32_t) inst,
    ARG(uint64_t) rs1, ARG(uint64_t) rs2, ARG(uint64_t) rs3, ARG(uint8_t) frm) {
    Int<7> opcode = inst & 0x7fU;
    bool fused = opcode == 0x43U || opcode == 0x47U || opcode == 0x4bU || opcode == 0x4fU;
    bool input_d = fused ? (((inst >> 25) & 3U) == 1U) : (((inst >> 25) & 1U) != 0U);
    bool convert_format = !fused && ((inst >> 27) & 31U) == 8U;
    bool src_double = convert_format ? !input_d : input_d;
    uint8_t input_rm = static_cast<uint8_t>((inst >> 12) & 7U);
    uint8_t effective_rm = (input_rm == FP_RM_DYN) ? frm : input_rm;

    operand_a.setnext(fpu_unpack(rs1, src_double));
    operand_b.setnext(fpu_unpack(rs2, input_d));
    operand_c.setnext(fpu_unpack(rs3, input_d));
    inst_q.setnext(inst);
    x_q.setnext(rs1);
    d_q.setnext(input_d);
    rm_q.setnext(effective_rm > FP_RM_RMM ? 0U : effective_rm);
    state.setnext(FPU_COMPUTE);
}

SERVICE(sNoutput, handshake=1, ready=(state == FPU_RESPONSE),
    RESP(uint64_t) result, RESP(uint8_t) fflags) {
    result = sn_result;
    fflags = sn_fflags.get().to<uint8_t>();
    state.setnext(FPU_IDLE);
}

TICK_IMPL() {
    uint8_t st = state;
    if (st == FPU_IDLE || st == FPU_RESPONSE) {
        return;
    }

    uint32_t inst_r = inst_q;
    uint8_t op = static_cast<uint8_t>((inst_r >> 27) & 31U);
    uint8_t f3 = static_cast<uint8_t>((inst_r >> 12) & 7U);
    Int<7> opcode = inst_r & 0x7fU;
    bool fused = opcode == 0x43U || opcode == 0x47U || opcode == 0x4bU || opcode == 0x4fU;
    bool divop = opcode == 0x53U && op == 3U;
    bool sqrtop = opcode == 0x53U && op == 11U;
    FpuUnpacked a = operand_a.get();
    FpuUnpacked b = operand_b.get();
    FpuUnpacked c = operand_c.get();

    if (st == FPU_COMPUTE) {
        if (divop || sqrtop) {
            state.setnext(FPU_DIV_PRESPEC0);
        } else if (fused || op == 0U || op == 1U || op == 2U) {
            FpuArithRequest request;
            request.a = a;
            request.b = b;
            request.c = c;
            request.arith_class = fused ? 3U : (op == 2U ? 2U : (op == 1U ? 1U : 0U));
            request.is_double = d_q;
            request.negate_product = opcode == 0x4bU || opcode == 0x4fU;
            request.negate_c = opcode == 0x47U || opcode == 0x4fU;
            request.rm = rm_q.get().to<uint8_t>();
            if (arithmetic_input(request)) {
                state.setnext(FPU_ARITH_WAIT);
            }
        } else if (op == 8U || op == 24U || op == 26U) {
            state.setnext(FPU_CVT_PREP);
        } else {
            computed.setnext(fpu_misc_calc(a, b, op, f3, x_q, d_q));
            state.setnext(FPU_PACK_IN);
        }
    } else if (st == FPU_ARITH_WAIT) {
        FpuArithResult result;
        if (arithmetic_output(result)) {
            computed.setnext(result);
            state.setnext(FPU_PACK_IN);
        }
    } else if (st == FPU_DIV_PRESPEC0) {
        // Same priority as the reference prepare stage, negative quiet NaNs
        // included.
        bool sign = sqrtop ? false : (a.sign != b.sign);
        int32_t scale = sqrtop ? (a.exponent - (d_q ? 52 : 23))
                               : (a.exponent - b.exponent);
        bool immediate = true;
        uint64_t prepared = fpu_canonical_nan(d_q);
        uint8_t pf = 0U;
        if (sqrtop) {
            if (a.snan) pf = static_cast<uint8_t>(FP_FFLAG_NV);
            else if (a.nan) pf = 0U;
            else if (a.sign && !a.zero) pf = static_cast<uint8_t>(FP_FFLAG_NV);
            else if (a.inf) prepared = fpu_infinity(false, d_q);
            else if (a.zero) prepared = fpu_zero(a.sign, d_q);
            else immediate = false;
        } else {
            if (a.snan || b.snan) pf = static_cast<uint8_t>(FP_FFLAG_NV);
            else if (a.nan || b.nan) pf = 0U;
            else if ((a.zero && b.zero) || (a.inf && b.inf)) pf = static_cast<uint8_t>(FP_FFLAG_NV);
            else if (a.inf) prepared = fpu_infinity(sign, d_q);
            else if (b.inf) prepared = fpu_zero(sign, d_q);
            else if (b.zero) {
                prepared = fpu_infinity(sign, d_q);
                pf = static_cast<uint8_t>(FP_FFLAG_DZ);
            } else if (a.zero) {
                prepared = fpu_zero(sign, d_q);
            } else {
                immediate = false;
            }
        }
        if (immediate) {
            div_spec_q.setnext(true);
            div_spec_value_q.setnext(prepared);
            div_spec_flags_q.setnext(pf);
            state.setnext(FPU_DIV_PRESPEC1);
        } else {
            div_spec_q.setnext(false);
            div_spec_value_q.setnext(0);
            div_spec_flags_q.setnext(0);
            state.setnext(FPU_DIV_START);
        }
    } else if (st == FPU_DIV_PRESPEC1) {
        FpuArithResult value;
        value.direct = div_spec_q;
        value.value = div_spec_value_q;
        value.flags = div_spec_flags_q.get().to<uint8_t>();
        value.sign = false;
        value.magnitude = 0;
        value.scale = 0;
        computed.setnext(value);
        state.setnext(FPU_PACK_IN);
    } else if (st == FPU_DIV_START) {
        bool sqrt = sqrtop;
        bool sign = sqrtop ? false : (a.sign != b.sign);
        int32_t scale = sqrtop ? (a.exponent - (d_q ? 52 : 23))
                               : (a.exponent - b.exponent);
        if (iterative_input(sqrt, sign, a.significand, b.significand, scale)) {
            state.setnext(FPU_ITERATE);
        }
    } else if (st == FPU_ITERATE) {
        bool sign = false;
        Int<256> magnitude = 0;
        int32_t scale = 0;
        if (iterative_output(sign, magnitude, scale)) {
            FpuArithResult value;
            value.direct = false;
            value.value = 0;
            value.flags = 0;
            value.sign = sign;
            value.magnitude = magnitude;
            value.scale = scale;
            computed.setnext(value);
            state.setnext(FPU_PACK_IN);
        }
    } else if (st == FPU_CVT_PREP) {
        bool source_double = (op == 8U) ? (((inst_r >> 25) & 1U) == 0U) : d_q;
        bool dest_double = (op == 8U) ? (((inst_r >> 25) & 1U) != 0U) : d_q;
        Int<5> type_field = (inst_r >> 20) & 31U;
        bool word_int = type_field == 0U || type_field == 1U;
        bool unsigned_int = type_field == 1U || type_field == 3U;
        uint64_t int_bits = x_q & (word_int ? 0xffffffffULL : ~0ULL);

        Int<256> prep_magnitude = Int<256>(a.significand);
        int32_t prep_scale = a.exponent - (source_double ? 52 : 23);
        bool prep_invalid = a.nan || a.inf;
        bool prep_sign = a.sign;
        bool prep_direct = true;
        uint64_t direct_value = fpu_canonical_nan(dest_double);
        uint8_t direct_flags = static_cast<uint8_t>(FP_FFLAG_NV);
        if (op == 8U) {
            direct_flags = a.snan ? static_cast<uint8_t>(FP_FFLAG_NV) : 0U;
            if (a.nan) prep_direct = true;
            else if (a.inf) direct_value = fpu_infinity(a.sign, dest_double);
            else if (a.zero) direct_value = fpu_zero(a.sign, dest_double);
            else prep_direct = false;
        } else if (op == 26U) {
            prep_direct = false;
            prep_sign = !unsigned_int &&
                        ((int_bits & (word_int ? 0x80000000ULL : 0x8000000000000000ULL)) != 0ULL);
            uint64_t mask = word_int ? 0xffffffffULL : ~0ULL;
            uint64_t abs_bits = prep_sign ? ((0ULL - int_bits) & mask) : int_bits;
            prep_magnitude = Int<256>(abs_bits);
            prep_scale = 0;
        } else {
            prep_direct = false;
        }

        cvt_magnitude.setnext(prep_magnitude);
        cvt_scale.setnext(prep_scale);
        cvt_invalid.setnext(prep_invalid);
        cvt_sign_q.setnext(prep_sign);
        cvt_integer_mag.setnext(Int<256>(0));
        cvt_shift.setnext(0);
        cvt_guard.setnext(false);
        cvt_sticky.setnext(false);
        cvt_inexact.setnext(false);

        if (op == 8U || op == 26U) {
            FpuArithResult value;
            value.direct = (op == 8U) ? prep_direct : false;
            value.value = (op == 8U) ? direct_value : 0ULL;
            value.flags = (op == 8U) ? direct_flags : 0U;
            value.sign = prep_sign;
            value.magnitude = (op == 8U && prep_direct) ? Int<256>(0) : prep_magnitude;
            value.scale = (op == 8U && prep_direct) ? 0 : prep_scale;
            computed.setnext(value);
            state.setnext(FPU_PACK_IN);
        } else {
            FpuArithResult value;
            value.direct = false;
            value.value = 0;
            value.flags = 0;
            value.sign = prep_sign;
            value.magnitude = prep_magnitude;
            value.scale = prep_scale;
            computed.setnext(value);
            state.setnext(FPU_CVT_SHIFT);
        }
    } else if (st == FPU_CVT_SHIFT) {
        // The single-cycle barrel shifts the significand towards the target
        // scale: right when the integer result is smaller than the magnitude,
        // left when it is larger.  A left shift that pushes the 53-bit
        // significand past bit 255 of the working width would truncate to a
        // small value and hide a range violation from CVT_LIMIT; such
        // magnitudes are always far outside the destination range, so they are
        // marked invalid here (this subsumes the reference's separate
        // cvt_scale >= 256 case).
        if (!cvt_invalid && !a.zero) {
            if (cvt_scale > 203) {
                cvt_invalid.setnext(true);
                cvt_integer_mag.setnext(Int<256>(0));
                cvt_shift.setnext(0);
            } else if (cvt_scale >= 0) {
                Int<256> cvt_input = cvt_magnitude;
                cvt_integer_mag.setnext(cvt_input << static_cast<uint32_t>(cvt_scale));
                cvt_shift.setnext(0);
            } else {
                uint32_t amount = static_cast<uint32_t>(-cvt_scale);
                Int<256> cvt_input = cvt_magnitude;
                cvt_integer_mag.setnext(amount < 256U ? (cvt_input >> amount)
                                                      : Int<256>(0));
                cvt_shift.setnext(static_cast<int32_t>(amount));
            }
        } else {
            cvt_integer_mag.setnext(Int<256>(0));
            cvt_shift.setnext(0);
        }
        state.setnext(FPU_CVT_GS);
    } else if (st == FPU_CVT_GS) {
        int32_t shift = cvt_shift;
        Int<256> magnitude = cvt_magnitude;
        bool guard = (shift > 0 && shift <= 256)
                         ? static_cast<bool>(magnitude.pick(static_cast<uint32_t>(shift - 1)))
                         : false;
        bool sticky;
        if (shift > 256) sticky = fpu_any_256(magnitude);
        else if (shift > 0) {
            sticky = fpu_low_bits_any_u64(fpu_limb256(magnitude, 0U),
                                          fpu_limb256(magnitude, 1U),
                                          fpu_limb256(magnitude, 2U),
                                          fpu_limb256(magnitude, 3U),
                                          static_cast<uint32_t>(shift - 1));
        } else sticky = false;
        cvt_guard.setnext(guard);
        cvt_sticky.setnext(sticky);
        cvt_inexact.setnext(guard || sticky);
        state.setnext(FPU_CVT_RND);
    } else if (st == FPU_CVT_RND) {
        Int<256> integer_mag = cvt_integer_mag;
        bool increment = (rm_q.get() == FP_RM_RNE && cvt_guard &&
                          (cvt_sticky || static_cast<bool>(integer_mag.at<0>()))) ||
                         (rm_q.get() == FP_RM_RDN && a.sign && cvt_inexact) ||
                         (rm_q.get() == FP_RM_RUP && !a.sign && cvt_inexact) ||
                         (rm_q.get() == FP_RM_RMM && cvt_guard);
        cvt_increment_q.setnext(increment);
        if (increment) {
            Int<256> next = cvt_integer_mag;
            uint64_t low = Int<32>(next.at<31, 0>()).to<uint64_t>();
            next.at<31, 0>() = Int<32>(static_cast<uint32_t>(low + 1ULL));
            cvt_integer_mag.setnext(next);
        }
        state.setnext(FPU_CVT_RND_HI);
    } else if (st == FPU_CVT_RND_HI) {
        Int<256> integer_now = cvt_integer_mag;
        if (cvt_increment_q && Int<32>(integer_now.at<31, 0>()).to<uint64_t>() == 0ULL) {
            Int<256> next = cvt_integer_mag;
            next.at<255, 32>() = Int<224>(Int<224>(next.at<255, 32>()) + Int<224>(1));
            cvt_integer_mag.setnext(next);
        }
        state.setnext(FPU_CVT_LIMIT);
    } else if (st == FPU_CVT_LIMIT) {
        Int<5> type_field = (inst_r >> 20) & 31U;
        bool word_int = type_field == 0U || type_field == 1U;
        bool unsigned_int = type_field == 1U || type_field == 3U;
        uint32_t width = word_int ? 32U : 64U;
        bool invalid = cvt_invalid;
        Int<256> magnitude = cvt_integer_mag;
        if (!invalid) {
            Int<256> signed_limit = Int<256>(1) << (width - 1U);
            Int<256> unsigned_limit = (Int<256>(1) << width) - Int<256>(1);
            if (unsigned_int) {
                if ((a.sign && fpu_any_256(magnitude)) || magnitude > unsigned_limit) invalid = true;
            } else if ((!a.sign && magnitude >= signed_limit) ||
                       (a.sign && magnitude > signed_limit)) {
                invalid = true;
            }
        }
        uint64_t final_value;
        if (invalid) {
            if (unsigned_int) {
                final_value = (a.sign && !a.nan) ? 0ULL
                                                 : (word_int ? 0xffffffffULL : ~0ULL);
            } else if (a.sign && !a.nan) {
                final_value = word_int ? 0x80000000ULL : 0x8000000000000000ULL;
            } else {
                final_value = word_int ? 0x7fffffffULL : 0x7fffffffffffffffULL;
            }
        } else {
            uint64_t mag_low = Int<64>(magnitude.at<63, 0>()).to<uint64_t>();
            final_value = cvt_sign_q ? (0ULL - mag_low) : mag_low;
        }
        if (word_int) {
            uint64_t low = final_value & 0xffffffffULL;
            final_value = ((low & 0x80000000ULL) != 0ULL)
                              ? (low | 0xffffffff00000000ULL) : low;
        }
        FpuArithResult value;
        value.direct = true;
        value.value = final_value;
        value.flags = invalid ? static_cast<uint8_t>(FP_FFLAG_NV)
                              : (cvt_inexact ? static_cast<uint8_t>(FP_FFLAG_NX) : 0U);
        value.sign = a.sign;
        value.magnitude = 0;
        value.scale = 0;
        computed.setnext(value);
        state.setnext(FPU_PACK_IN);
    } else if (st == FPU_PACK_IN) {
        FpuArithResult value = computed.get();
        pack_direct.setnext(value.direct);
        pack_value.setnext(value.value);
        pack_flags.setnext(value.flags);
        pack_sign.setnext(value.sign);
        pack_magnitude.setnext(value.magnitude);
        pack_scale.setnext(value.scale);
        state.setnext(FPU_PACK_LOD);
    } else if (st == FPU_PACK_LOD) {
        pack_msb_q.setnext(fpu_highest_set_bit_256(pack_magnitude.get()));
        state.setnext(FPU_PACK_EXP);
    } else if (st == FPU_PACK_EXP) {
        int32_t emin = d_q ? -1022 : -126;
        Int<256> magnitude = pack_magnitude;
        pack_exponent.setnext(fpu_any_256(magnitude)
                                  ? pack_scale + static_cast<int32_t>(pack_msb_q.get().to<uint32_t>())
                                  : emin);
        state.setnext(FPU_PACK_S0);
    } else if (st == FPU_PACK_S0) {
        int32_t emin = d_q ? -1022 : -126;
        uint32_t fraction_bits = (d_q ? 53U : 24U) - 1U;
        pack_target_scale_q.setnext(pack_exponent >= emin
                                        ? pack_exponent - static_cast<int32_t>(fraction_bits)
                                        : emin - static_cast<int32_t>(fraction_bits));
        state.setnext(FPU_PACK_SHIFT);
    } else if (st == FPU_PACK_SHIFT) {
        int32_t emin = d_q ? -1022 : -126;
        int32_t signed_shift = pack_target_scale_q - pack_scale;
        int64_t magnitude_shift = signed_shift < 0 ? -static_cast<int64_t>(signed_shift)
                                                   : static_cast<int64_t>(signed_shift);
        Int<256> magnitude = pack_magnitude;
        if (!fpu_any_256(magnitude)) {
            pack_exponent.setnext(emin);
            pack_shift_right.setnext(true);
            pack_shift_remaining.setnext(0U);
            pack_shift_wide.setnext(false);
            pack_shift_exact.setnext(false);
        } else {
            pack_shift_right.setnext(signed_shift >= 0);
            pack_shift_remaining.setnext(magnitude_shift >= 256 ? 0U
                                                                : static_cast<uint32_t>(magnitude_shift));
            pack_shift_wide.setnext(magnitude_shift >= 256);
            pack_shift_exact.setnext(magnitude_shift == 256);
        }
        pack_shifted.setnext(magnitude);
        pack_guard.setnext(false);
        pack_sticky_q.setnext(false);
        state.setnext(FPU_PACK_SHIFT_1);
    } else if (st == FPU_PACK_SHIFT_1) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 1U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<0>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard);
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 1U);
            } else {
                pack_shifted.setnext(shifted << 1U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~1U);
        }
        state.setnext(FPU_PACK_SHIFT_2);
    } else if (st == FPU_PACK_SHIFT_2) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 2U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<1>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      static_cast<bool>(shifted.at<0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 2U);
            } else {
                pack_shifted.setnext(shifted << 2U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~2U);
        }
        state.setnext(FPU_PACK_SHIFT_4);
    } else if (st == FPU_PACK_SHIFT_4) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 4U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<3>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      ReduceOr(shifted.at<2, 0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 4U);
            } else {
                pack_shifted.setnext(shifted << 4U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~4U);
        }
        state.setnext(FPU_PACK_SHIFT_8);
    } else if (st == FPU_PACK_SHIFT_8) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 8U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<7>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      ReduceOr(shifted.at<6, 0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 8U);
            } else {
                pack_shifted.setnext(shifted << 8U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~8U);
        }
        state.setnext(FPU_PACK_SHIFT_16);
    } else if (st == FPU_PACK_SHIFT_16) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 16U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<15>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      ReduceOr(shifted.at<14, 0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 16U);
            } else {
                pack_shifted.setnext(shifted << 16U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~16U);
        }
        state.setnext(FPU_PACK_SHIFT_32);
    } else if (st == FPU_PACK_SHIFT_32) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 32U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<31>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      ReduceOr(shifted.at<30, 0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 32U);
            } else {
                pack_shifted.setnext(shifted << 32U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~32U);
        }
        state.setnext(FPU_PACK_SHIFT_64);
    } else if (st == FPU_PACK_SHIFT_64) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 64U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<63>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      ReduceOr(shifted.at<62, 0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 64U);
            } else {
                pack_shifted.setnext(shifted << 64U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~64U);
        }
        state.setnext(FPU_PACK_SHIFT_128);
    } else if (st == FPU_PACK_SHIFT_128) {
        Int<256> shifted = pack_shifted;
        if ((pack_shift_remaining.get() & 128U) != 0U) {
            if (pack_shift_right) {
                bool new_guard = static_cast<bool>(shifted.at<127>());
                pack_sticky_q.setnext(pack_sticky_q || pack_guard ||
                                      ReduceOr(shifted.at<126, 0>()));
                pack_guard.setnext(new_guard);
                pack_shifted.setnext(shifted >> 128U);
            } else {
                pack_shifted.setnext(shifted << 128U);
            }
            pack_shift_remaining.setnext(pack_shift_remaining.get() & ~128U);
        }
        state.setnext(FPU_PACK_S2);
    } else if (st == FPU_PACK_S2) {
        Int<256> shifted = pack_shifted;
        if (pack_shift_wide) {
            pack_rounded.setnext(Int<256>(0));
            if (pack_shift_right && pack_shift_exact) {
                pack_guard.setnext(static_cast<bool>(shifted.at<255>()));
                pack_sticky_q.setnext(ReduceOr(shifted.at<254, 0>()));
            } else if (pack_shift_right) {
                pack_guard.setnext(false);
                pack_sticky_q.setnext(fpu_any_256(shifted));
            } else {
                pack_guard.setnext(false);
                pack_sticky_q.setnext(false);
            }
        } else {
            pack_rounded.setnext(pack_shifted);
        }
        state.setnext(FPU_PACK_S3);
    } else if (st == FPU_PACK_S3) {
        Int<256> rounded = pack_rounded;
        bool increment = (rm_q.get() == FP_RM_RNE && pack_guard &&
                          (pack_sticky_q || static_cast<bool>(rounded.at<0>()))) ||
                         (rm_q.get() == FP_RM_RDN && pack_sign && (pack_guard || pack_sticky_q)) ||
                         (rm_q.get() == FP_RM_RUP && !pack_sign && (pack_guard || pack_sticky_q)) ||
                         (rm_q.get() == FP_RM_RMM && pack_guard);
        if (increment) {
            Int<256> next = rounded;
            uint64_t low = Int<32>(next.at<31, 0>()).to<uint64_t>();
            next.at<31, 0>() = Int<32>(static_cast<uint32_t>(low + 1ULL));
            pack_rounded.setnext(next);
        }
        pack_inexact.setnext(pack_guard || pack_sticky_q);
        pack_increment_q.setnext(increment);
        state.setnext(FPU_PACK_S3_HIGH);
    } else if (st == FPU_PACK_S3_HIGH) {
        Int<256> rounded_now = pack_rounded;
        if (pack_increment_q && Int<32>(rounded_now.at<31, 0>()).to<uint64_t>() == 0ULL) {
            Int<256> next = pack_rounded;
            uint64_t high = Int<32>(next.at<63, 32>()).to<uint64_t>();
            next.at<63, 32>() = Int<32>(static_cast<uint32_t>(high + 1ULL));
            pack_rounded.setnext(next);
        }
        state.setnext(FPU_PACK_S4);
    } else if (st == FPU_PACK_S4) {
        uint32_t precision = d_q ? 53U : 24U;
        Int<256> rounded = pack_rounded;
        if (static_cast<bool>(rounded.pick(precision))) {
            pack_rounded.setnext(rounded >> 1U);
            pack_exponent.setnext(pack_exponent + 1);
        }
        state.setnext(FPU_PACK_S5);
    } else if (st == FPU_PACK_S5) {
        int32_t emax = d_q ? 1023 : 127;
        int32_t emin = d_q ? -1022 : -126;
        int32_t bias = d_q ? 1023 : 127;
        uint32_t fraction_bits = (d_q ? 53U : 24U) - 1U;
        Int<256> rounded = pack_rounded;
        bool normal = static_cast<bool>(rounded.pick(fraction_bits));
        uint64_t value;
        uint8_t flags;
        if (pack_exponent > emax) {
            flags = static_cast<uint8_t>(FP_FFLAG_OF | FP_FFLAG_NX);
            bool to_infinity = rm_q.get() == FP_RM_RNE || rm_q.get() == FP_RM_RMM ||
                               (rm_q.get() == FP_RM_RUP && !pack_sign) ||
                               (rm_q.get() == FP_RM_RDN && pack_sign);
            if (to_infinity) value = fpu_infinity(pack_sign, d_q);
            else if (d_q) value = (pack_sign ? 0x8000000000000000ULL : 0ULL) | 0x7fefffffffffffffULL;
            else value = 0xffffffff00000000ULL | (pack_sign ? 0x80000000ULL : 0ULL) | 0x7f7fffffULL;
        } else if (d_q) {
            uint64_t fraction = Int<52>(rounded.at<51, 0>()).to<uint64_t>();
            uint64_t exp_field = normal
                ? static_cast<uint64_t>((pack_exponent < emin ? emin : pack_exponent) + bias)
                : 0ULL;
            value = (pack_sign ? 0x8000000000000000ULL : 0ULL) | (exp_field << 52) | fraction;
            flags = (pack_inexact ? static_cast<uint8_t>(FP_FFLAG_NX) : 0U) |
                    ((!normal && pack_inexact) ? static_cast<uint8_t>(FP_FFLAG_UF) : 0U);
        } else {
            uint64_t fraction = Int<23>(rounded.at<22, 0>()).to<uint64_t>();
            uint64_t exp_field = normal
                ? static_cast<uint64_t>((pack_exponent < emin ? emin : pack_exponent) + bias)
                : 0ULL;
            uint64_t raw = (pack_sign ? 0x80000000ULL : 0ULL) | (exp_field << 23) | fraction;
            value = fpu_box(raw, false);
            flags = (pack_inexact ? static_cast<uint8_t>(FP_FFLAG_NX) : 0U) |
                    ((!normal && pack_inexact) ? static_cast<uint8_t>(FP_FFLAG_UF) : 0U);
        }
        if (pack_direct) {
            sn_result.setnext(pack_value);
            sn_fflags.setnext(pack_flags);
        } else {
            sn_result.setnext(value);
            sn_fflags.setnext(flags);
        }
        state.setnext(FPU_RESPONSE);
    }
}
