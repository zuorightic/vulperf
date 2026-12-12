#pragma once

#include <defhelper.hpp>

#include "header.hpp"

// Standalone arithmetic pipeline of the RV64FD unit: FADD/FSUB, FMUL and the
// fused FMADD/FMSUB/FNMADD/FNMSUB family.
//
// This mirror of FPUArithmetic.sv keeps the same pipeline shape: one in-flight
// request (arith_in handshake) and a stored response (arith_out handshake) that
// is presented in the cycle its producing state is entered and held until it is
// consumed.  Every register, every per-state combinational boundary and every
// state transition is copied from the reference, so the generated RTL has the
// same flop set and the same critical paths.  Operand unpacking and the shared
// normalization/rounding/encoding stages stay in the FPU.
INTERFACE() {
    SERVICE(arith_in, handshake=1, ARG(FpuArithRequest) request);
    SERVICE(arith_out, handshake=1, RESP(FpuArithResult) result);
}

HELPER() {
enum FpuArithState : uint8_t {
    FPUA_IDLE = 0,
    FPUA_ADD_PREP = 2, FPUA_ADD_SCALE = 3, FPUA_ADD_ALIGN = 4, FPUA_ADD_SHIFT = 5,
    FPUA_ADD_CMP = 6, FPUA_ADD_SUM0 = 7, FPUA_ADD_SUM1 = 8, FPUA_ADD_SUM2 = 9,
    FPUA_ADD_SUM3 = 10, FPUA_ADD_SUM4 = 11, FPUA_ADD_SUM5 = 12,
    FPUA_MUL_PRODUCT = 13, FPUA_MUL_TERM = 14, FPUA_MUL_SHIFT = 15,
    FPUA_MUL_ACC_LO = 16, FPUA_MUL_ACC_HI = 17, FPUA_MUL_DONE = 18,
    FPUA_FMA_PRODUCT = 19, FPUA_FMA_SPECIAL = 20, FPUA_FMA_SCALE0 = 21,
    FPUA_FMA_SCALE1 = 22, FPUA_FMA_ALIGN_P = 23, FPUA_FMA_ALIGN_C = 24,
    FPUA_FMA_CMP = 25, FPUA_FMA_SUM0 = 26, FPUA_FMA_SUM1 = 27,
    FPUA_FMA_SUM2 = 28, FPUA_FMA_SUM3 = 29, FPUA_FMA_SUM4 = 30, FPUA_FMA_SUM5 = 31
};

inline uint16_t fpuarith_sig_chunk(uint64_t significand, uint8_t index) {
    if (index == 0U) return significand & 0xffffULL;
    if (index == 1U) return (significand >> 16U) & 0xffffULL;
    if (index == 2U) return (significand >> 32U) & 0xffffULL;
    return (significand >> 48U) & 0x1fULL;
}

// ---------------------------------------------------------------------------
// Special-class detection.
//
// FPUArithmetic.sv keeps add_special_q_comb / mul_special_q_comb /
// fma_special_q_comb as always_comb signals that feed both the response mux and
// the state machine.  Wires are not observable across the tick/service boundary
// in VulCPP, so the same combinational function is inlined at each use site
// instead: it is evaluated from the operand registers in the cycle the
// producing state is entered, exactly like the reference combinational block,
// and structural hashing folds the identical cones back into one.
//
// The three predicates are `static` so that they are also callable from the
// module's read-only QUERY (used by the verification harness to observe
// resp_valid without duplicating the condition).
// ---------------------------------------------------------------------------
static inline bool fpuarith_add_is_special(const FpuUnpacked &a, const FpuUnpacked &b,
                                    bool b_sign) {
    if (a.nan || b.nan) return true;
    if (a.inf && b.inf && a.sign != b_sign) return true;
    if (a.inf) return true;
    if (b.inf) return true;
    if (a.zero && b.zero) return true;
    if (a.zero) return true;
    if (b.zero) return true;
    return false;
}

static inline bool fpuarith_mul_is_special(const FpuUnpacked &a, const FpuUnpacked &b) {
    if (a.snan || b.snan) return true;
    if (a.nan || b.nan) return true;
    if ((a.inf && b.zero) || (a.zero && b.inf)) return true;
    if (a.inf || b.inf) return true;
    if (a.zero || b.zero) return true;
    return false;
}

static inline bool fpuarith_fma_is_special(const FpuUnpacked &a, const FpuUnpacked &b,
                                    const FpuUnpacked &c, bool product_sign,
                                    bool c_sign) {
    if (a.snan || b.snan || c.snan || (a.inf && b.zero) || (a.zero && b.inf))
        return true;
    if (a.nan || b.nan || c.nan) return true;
    if ((a.inf || b.inf) && c.inf && product_sign != c_sign) return true;
    if (a.inf || b.inf) return true;
    if (c.inf) return true;
    return false;
}

// Add/subtract special-class outcome.  b_sign and b_raw are the second operand
// with the subtract sign flip of add_b_sign / add_b_raw already applied.
inline bool fpuarith_add_special(const FpuUnpacked &a, const FpuUnpacked &b,
                                 bool b_sign, uint64_t b_raw, bool is_double,
                                 uint8_t rm, uint64_t &value, uint8_t &flags) {
    value = 0;
    flags = 0;
    if (a.nan || b.nan) {
        value = fpu_canonical_nan(is_double);
        flags = (a.snan || b.snan) ? static_cast<uint8_t>(FP_FFLAG_NV) : 0U;
        return true;
    }
    if (a.inf && b.inf && a.sign != b_sign) {
        value = fpu_canonical_nan(is_double);
        flags = static_cast<uint8_t>(FP_FFLAG_NV);
        return true;
    }
    if (a.inf) { value = fpu_infinity(a.sign, is_double); return true; }
    if (b.inf) { value = fpu_infinity(b_sign, is_double); return true; }
    if (a.zero && b.zero) {
        value = fpu_zero((a.sign == b_sign) ? a.sign : (rm == FP_RM_RDN), is_double);
        return true;
    }
    if (a.zero) {
        value = is_double ? b_raw : (0xffffffff00000000ULL | (b_raw & 0xffffffffULL));
        return true;
    }
    if (b.zero) {
        value = is_double ? a.raw : (0xffffffff00000000ULL | (a.raw & 0xffffffffULL));
        return true;
    }
    return false;
}

// Fused multiply-add special-class outcome (priority per the reference).
inline bool fpuarith_fma_special(const FpuUnpacked &a, const FpuUnpacked &b,
                                 const FpuUnpacked &c, bool product_sign, bool c_sign,
                                 bool is_double, uint64_t &value, uint8_t &flags) {
    value = fpu_canonical_nan(is_double);
    flags = 0U;
    if (a.snan || b.snan || c.snan || (a.inf && b.zero) || (a.zero && b.inf)) {
        flags = static_cast<uint8_t>(FP_FFLAG_NV);
        return true;
    }
    if (a.nan || b.nan || c.nan) { flags = 0U; return true; }
    if ((a.inf || b.inf) && c.inf && product_sign != c_sign) {
        flags = static_cast<uint8_t>(FP_FFLAG_NV);
        return true;
    }
    if (a.inf || b.inf) { value = fpu_infinity(product_sign, is_double); flags = 0U; return true; }
    if (c.inf) { value = fpu_infinity(c_sign, is_double); flags = 0U; return true; }
    return false;
}

// Multiply special-class outcome (priority per the reference).
inline bool fpuarith_mul_special(const FpuUnpacked &a, const FpuUnpacked &b,
                                 bool product_sign, bool is_double,
                                 uint64_t &value, uint8_t &flags) {
    value = fpu_canonical_nan(is_double);
    flags = 0U;
    if (a.snan || b.snan) { flags = static_cast<uint8_t>(FP_FFLAG_NV); return true; }
    if (a.nan || b.nan) { flags = 0U; return true; }
    if ((a.inf && b.zero) || (a.zero && b.inf)) {
        flags = static_cast<uint8_t>(FP_FFLAG_NV);
        return true;
    }
    if (a.inf || b.inf) { value = fpu_infinity(product_sign, is_double); flags = 0U; return true; }
    if (a.zero || b.zero) { value = fpu_zero(product_sign, is_double); flags = 0U; return true; }
    return false;
}

// Sign of the 256-bit add/subtract sum, including the zero-magnitude fix-up of
// the reference (add_zero_magnitude / add_sum_sign).
inline bool fpuarith_add_sum_sign(const Int<256> &sum, bool sum_sign_q,
                                  bool eq_sign_q, bool sign_a_q, bool sign_b_q,
                                  uint8_t rm) {
    if (!fpu_any_256(sum)) {
        return eq_sign_q ? sign_a_q
             : ((sign_a_q == sign_b_q) ? sign_a_q : (rm == FP_RM_RDN));
    }
    return sum_sign_q;
}

// Sign of the 256-bit FMA sum, including the zero-magnitude fix-up
// (fma_sum_q_eq_zero / fma_sum_sign).
inline bool fpuarith_fma_sum_sign(bool eq_zero, uint8_t sum_sel_q, bool product_sign_q,
                                  bool c_sign_q, uint8_t rm) {
    if (eq_zero) return (product_sign_q == c_sign_q) ? product_sign_q : (rm == FP_RM_RDN);
    return (sum_sel_q == 2U) ? c_sign_q : product_sign_q;
}

inline int32_t fpuarith_add_scale(const FpuUnpacked &x, bool is_double) {
    return x.exponent - (is_double ? 52 : 23);
}
}

REGISTER_MUL(state, uint8_t, 2) { state = FPUA_IDLE; }

REGISTER(a_q, FpuUnpacked) { a_q = fpu_unpack(0, true); }
REGISTER(b_q, FpuUnpacked) { b_q = fpu_unpack(0, true); }
REGISTER(c_q, FpuUnpacked) { c_q = fpu_unpack(0, true); }
REGISTER(class_q, uint8_t) { class_q = 0; }
REGISTER(d_q, bool) { d_q = false; }
REGISTER(rm_q, uint8_t) { rm_q = 0; }
REGISTER(neg_product_q, bool) { neg_product_q = false; }
REGISTER(neg_c_q, bool) { neg_c_q = false; }
REGISTER(subtract_q, bool) { subtract_q = false; }

REGISTER(add_scale_a_q, int32_t) { add_scale_a_q = 0; }
REGISTER(add_scale_b_q, int32_t) { add_scale_b_q = 0; }
REGISTER(add_common_scale_q, int32_t) { add_common_scale_q = 0; }
REGISTER(add_align_amt_a, int32_t) { add_align_amt_a = 0; }
REGISTER(add_align_amt_b, int32_t) { add_align_amt_b = 0; }
REGISTER(add_mag_a_q, Int<256>) { add_mag_a_q = 0; }
REGISTER(add_mag_b_q, Int<256>) { add_mag_b_q = 0; }
REGISTER(add_sum_sel_q, Int<2>) { add_sum_sel_q = 0; }
REGISTER(add_sum_carry_q, bool) { add_sum_carry_q = false; }
// add_sum is kept as one register per bit segment, mirroring the reference's
// per-state part-selects: bits [127:0], [191:128], [223:192], [239:224],
// [247:240] and [255:248].
REGISTER(add_sum_seg_lo, Int<128>) { add_sum_seg_lo = 0; }
REGISTER(add_sum_seg_64, Int<64>) { add_sum_seg_64 = 0; }
REGISTER(add_sum_seg_32, Int<32>) { add_sum_seg_32 = 0; }
REGISTER(add_sum_seg_16, Int<16>) { add_sum_seg_16 = 0; }
REGISTER(add_sum_seg_8a, Int<8>) { add_sum_seg_8a = 0; }
REGISTER(add_sum_seg_8b, Int<8>) { add_sum_seg_8b = 0; }
REGISTER(add_sum_sign_q, bool) { add_sum_sign_q = false; }
REGISTER(add_eq_sign_q, bool) { add_eq_sign_q = false; }
REGISTER(add_sign_a_q, bool) { add_sign_a_q = false; }
REGISTER(add_sign_b_q, bool) { add_sign_b_q = false; }

REGISTER(mul_accum, Int<106>) { mul_accum = 0; }
REGISTER(mul_carry_q, bool) { mul_carry_q = false; }
REGISTER(mul_term_q, uint32_t) { mul_term_q = 0; }
REGISTER(mul_term_shifted_q, Int<106>) { mul_term_shifted_q = 0; }
REGISTER(mul_term_hi_q, Int<53>) { mul_term_hi_q = 0; }
REGISTER(mul_a_index, uint8_t) { mul_a_index = 0; }
REGISTER(mul_b_index, uint8_t) { mul_b_index = 0; }
REGISTER(mul_fma, bool) { mul_fma = false; }

REGISTER(fma_product_value, Int<106>) { fma_product_value = 0; }
REGISTER(fma_product_scale_q, int32_t) { fma_product_scale_q = 0; }
REGISTER(fma_c_scale_q, int32_t) { fma_c_scale_q = 0; }
REGISTER(fma_common_scale_q, int32_t) { fma_common_scale_q = 0; }
REGISTER(fma_round_scale_q, int32_t) { fma_round_scale_q = 0; }
REGISTER(fma_align_amt_p, int32_t) { fma_align_amt_p = 0; }
REGISTER(fma_align_amt_c, int32_t) { fma_align_amt_c = 0; }
REGISTER(fma_product_sign_q, bool) { fma_product_sign_q = false; }
REGISTER(fma_c_sign_q, bool) { fma_c_sign_q = false; }
REGISTER(fma_product_mag, Int<256>) { fma_product_mag = 0; }
REGISTER(fma_c_mag, Int<256>) { fma_c_mag = 0; }
REGISTER(fma_sum_sel_q, uint8_t) { fma_sum_sel_q = 0; }
REGISTER(fma_sum_carry_q, bool) { fma_sum_carry_q = false; }
// Same per-segment split as add_sum.
REGISTER(fma_sum_seg_lo, Int<128>) { fma_sum_seg_lo = 0; }
REGISTER(fma_sum_seg_64, Int<64>) { fma_sum_seg_64 = 0; }
REGISTER(fma_sum_seg_32, Int<32>) { fma_sum_seg_32 = 0; }
REGISTER(fma_sum_seg_16, Int<16>) { fma_sum_seg_16 = 0; }
REGISTER(fma_sum_seg_8a, Int<8>) { fma_sum_seg_8a = 0; }
REGISTER(fma_sum_seg_8b, Int<8>) { fma_sum_seg_8b = 0; }
REGISTER(fma_sum_q_eq_zero, bool) { fma_sum_q_eq_zero = false; }

// Request acceptance is the IDLE state of the reference state machine.
SERVICE(arith_in,
    handshake=1,
    ready=(state == FPUA_IDLE),
    ARG(FpuArithRequest) request) {
    a_q.setnext(request.a);
    b_q.setnext(request.b);
    c_q.setnext(request.c);
    class_q.setnext(request.arith_class);
    d_q.setnext(request.is_double);
    rm_q.setnext(request.rm);
    neg_product_q.setnext(request.negate_product);
    neg_c_q.setnext(request.negate_c);
    subtract_q.setnext(request.arith_class == 1U);

    if (request.arith_class == 2U) state.setnext<0>(FPUA_MUL_PRODUCT);
    else if (request.arith_class == 3U) state.setnext<0>(FPUA_FMA_PRODUCT);
    else state.setnext<0>(FPUA_ADD_PREP);
}

// resp_valid of the reference, plus the response mux that is assembled from the
// pipeline registers in the cycle the producing state is entered.  The special
// cases short-circuit in ADD_PREP / MUL_PRODUCT / FMA_PRODUCT, which is why the
// detection functions appear here as well as in the state machine.
SERVICE(arith_out,
    handshake=1,
    ready=(state == FPUA_ADD_SUM5) ||
          (state == FPUA_MUL_DONE && !mul_fma) ||
          (state == FPUA_FMA_SUM5) ||
          (state == FPUA_ADD_PREP &&
           fpuarith_add_is_special(a_q.get(), b_q.get(), b_q.get().sign != subtract_q)) ||
          (state == FPUA_MUL_PRODUCT && fpuarith_mul_is_special(a_q.get(), b_q.get())) ||
          (state == FPUA_FMA_PRODUCT &&
           fpuarith_fma_is_special(a_q.get(), b_q.get(), c_q.get(),
                                   (a_q.get().sign != b_q.get().sign) != neg_product_q,
                                   c_q.get().sign != neg_c_q)),
    RESP(FpuArithResult) result) {
    uint8_t st = state;
    bool b_sign = b_q.get().sign != subtract_q;
    uint64_t b_raw = b_q.get().raw ^ (subtract_q ?
        (d_q ? 0x8000000000000000ULL : 0x0000000080000000ULL) : 0ULL);
    bool mul_sign = a_q.get().sign != b_q.get().sign;
    int32_t mul_scale = a_q.get().exponent + b_q.get().exponent - (d_q ? 104 : 46);
    uint64_t special_value = 0;
    uint8_t special_flags = 0;
    if (st == FPUA_ADD_SUM5) {
        int32_t scale_a = fpuarith_add_scale(a_q.get(), d_q);
        int32_t scale_b = fpuarith_add_scale(b_q.get(), d_q);
        Int<256> add_sum_value = Cat(add_sum_seg_8b.get(), add_sum_seg_8a.get(),
                                     add_sum_seg_16.get(), add_sum_seg_32.get(),
                                     add_sum_seg_64.get(), add_sum_seg_lo.get());
        result.direct = false;
        result.value = 0;
        result.flags = 0;
        result.sign = fpuarith_add_sum_sign(add_sum_value, add_sum_sign_q,
                                            add_eq_sign_q, add_sign_a_q,
                                            add_sign_b_q, rm_q);
        result.magnitude = add_sum_value;
        result.scale = ((scale_a >= scale_b) ? scale_a : scale_b) - 128;
    } else if (st == FPUA_MUL_DONE) {
        result.direct = false;
        result.value = 0;
        result.flags = 0;
        result.sign = mul_sign;
        result.magnitude = Int<256>(mul_accum.get());
        result.scale = mul_scale;
    } else if (st == FPUA_FMA_SUM5) {
        Int<256> fma_sum_value = Cat(fma_sum_seg_8b.get(), fma_sum_seg_8a.get(),
                                     fma_sum_seg_16.get(), fma_sum_seg_32.get(),
                                     fma_sum_seg_64.get(), fma_sum_seg_lo.get());
        result.direct = false;
        result.value = 0;
        result.flags = 0;
        result.sign = fpuarith_fma_sum_sign(fma_sum_q_eq_zero, fma_sum_sel_q,
                                            fma_product_sign_q, fma_c_sign_q, rm_q);
        result.magnitude = fma_sum_value;
        result.scale = fma_round_scale_q;
    } else if (st == FPUA_ADD_PREP) {
        fpuarith_add_special(a_q.get(), b_q.get(), b_sign, b_raw, d_q, rm_q,
                             special_value, special_flags);
        result.direct = true;
        result.value = special_value;
        result.flags = special_flags;
        result.sign = false;
        result.magnitude = 0;
        result.scale = 0;
    } else if (st == FPUA_MUL_PRODUCT) {
        fpuarith_mul_special(a_q.get(), b_q.get(), mul_sign, d_q,
                             special_value, special_flags);
        result.direct = true;
        result.value = special_value;
        result.flags = special_flags;
        result.sign = mul_sign;
        result.magnitude = 0;
        result.scale = mul_scale;
    } else if (st == FPUA_FMA_PRODUCT) {
        bool product_sign = (a_q.get().sign != b_q.get().sign) != neg_product_q;
        bool c_sign = c_q.get().sign != neg_c_q;
        fpuarith_fma_special(a_q.get(), b_q.get(), c_q.get(), product_sign, c_sign,
                             d_q, special_value, special_flags);
        result.direct = true;
        result.value = special_value;
        result.flags = special_flags;
        result.sign = false;
        result.magnitude = 0;
        result.scale = 0;
    } else {
        result.direct = false;
        result.value = 0;
        result.flags = 0;
        result.sign = false;
        result.magnitude = 0;
        result.scale = 0;
    }
    state.setnext<0>(FPUA_IDLE);
}

TICK_IMPL() {
    // The per-cycle behaviour is one explicit `if / else if / ... / else` chain
    // over the pipeline state, one arm per state and in the order of the
    // reference case statement: IDLE, ADD_PREP..ADD_SUM5, MUL_PRODUCT..MUL_DONE,
    // FMA_PRODUCT..FMA_SUM5, with the reference `default` arm as the final
    // `else`.  The arms are mutually exclusive by construction, which is what a
    // backend needs in order to collapse the chain into a parallel state mux -
    // the same shape the reference case statement presents.
    //
    // Each arm carries the combinational logic of that stage (the operands it
    // reads, the adder segment or shifter it owns) together with the register
    // updates the stage performs, so no datapath is evaluated in a cycle that
    // does not use it.
    //
    // The operand-select decode is common to every SUM arm, so it is hoisted
    // above the chain and evaluated once instead of five times per ladder.
    bool add_op_add = add_sum_sel_q.get() == 0U;
    bool add_op_ab = add_sum_sel_q.get() == 1U;
    bool fma_op_add = fma_sum_sel_q == 0U;
    bool fma_op_pc = fma_sum_sel_q == 1U;

    // add_sum and fma_sum are held one register per bit segment, exactly like
    // the reference's per-state part-selects.  Each arm updates only the
    // segment (or carry / state) it owns and writes it directly, so every
    // segment keeps its own write condition.
    if (state == FPUA_IDLE) {
        // arith_in latches the request and enters the first pipeline state.
    }

    else if (state == FPUA_ADD_PREP) {
        // Subtract flips the sign of the second operand, as in the reference.
        bool add_b_sign = b_q.get().sign != subtract_q;
        if (!fpuarith_add_is_special(a_q.get(), b_q.get(), add_b_sign)) {
            add_scale_a_q.setnext(a_q.get().exponent - (d_q ? 52 : 23));
            add_scale_b_q.setnext(b_q.get().exponent - (d_q ? 52 : 23));
            state.setnext<1>(FPUA_ADD_SCALE);
        }
        // Otherwise arith_out stores the special result and returns to IDLE.
    }

    else if (state == FPUA_ADD_SCALE) {
        int32_t add_scale_a = a_q.get().exponent - (d_q ? 52 : 23);
        int32_t add_scale_b = b_q.get().exponent - (d_q ? 52 : 23);
        add_common_scale_q.setnext((add_scale_a >= add_scale_b) ? add_scale_a : add_scale_b);
        state.setnext<1>(FPUA_ADD_ALIGN);
    }

    else if (state == FPUA_ADD_ALIGN) {
        add_align_amt_a.setnext(add_common_scale_q - add_scale_a_q);
        add_align_amt_b.setnext(add_common_scale_q - add_scale_b_q);
        state.setnext<1>(FPUA_ADD_SHIFT);
    }

    else if (state == FPUA_ADD_SHIFT) {
        // Jam shifter of the reference, run once per operand from the
        // registered align amounts.
        uint32_t add_shift_amt_a =
            (add_align_amt_a >= 0) ? static_cast<uint32_t>(add_align_amt_a) : 0U;
        uint32_t add_shift_amt_b =
            (add_align_amt_b >= 0) ? static_cast<uint32_t>(add_align_amt_b) : 0U;
        add_mag_a_q.setnext(fpu_shift_right_jam_256(
            Int<256>(a_q.get().significand) << 128U, add_shift_amt_a));
        add_mag_b_q.setnext(fpu_shift_right_jam_256(
            Int<256>(b_q.get().significand) << 128U, add_shift_amt_b));
        state.setnext<1>(FPUA_ADD_CMP);
    }

    else if (state == FPUA_ADD_CMP) {
        // Op-select from the aligned operands; the sign is latched with it so
        // that the response never chains into the 256 bit compare.
        bool add_b_sign = b_q.get().sign != subtract_q;
        Int<2> add_sum_sel = (a_q.get().sign == add_b_sign)
            ? Int<2>(0) : ((add_mag_a_q.get() >= add_mag_b_q.get()) ? Int<2>(1) : Int<2>(2));
        add_eq_sign_q.setnext(a_q.get().sign == add_b_sign);
        add_sign_a_q.setnext(a_q.get().sign);
        add_sign_b_q.setnext(add_b_sign);
        add_sum_sel_q.setnext(add_sum_sel);
        add_sum_sign_q.setnext((add_sum_sel == 2U) ? add_b_sign : a_q.get().sign);
        state.setnext<1>(FPUA_ADD_SUM0);
    }

    else if (state == FPUA_ADD_SUM0) {
        // Low 128 bits; bit 128 is the carry into the segment ladder.
        Int<129> mag_a = add_mag_a_q.get().at<127, 0>();
        Int<129> mag_b = add_mag_b_q.get().at<127, 0>();

        // Three adders run in parallel, one per op-select case, and the result
        // is picked 3:1 afterwards: the adder inputs become constants instead
        // of the outputs of operand muxes, trading two extra adders per
        // segment for a shorter path.
        //
        // Two's complement form: complement the 128 bit slice first and only
        // then zero-extend it, exactly like the reference's
        // {1'b0,~add_mag_b_q[127:0]}.  Complementing the already widened
        // operand would flip the dedicated carry bit as well and therefore
        // invert the adder's carry out.
        Int<129> add_sum_lo_add = AddCarry<129>(mag_a, mag_b, false);
        Int<129> add_sum_lo_ab = AddCarry<129>(mag_a, Int<129>(~mag_b.at<127, 0>()), true);
        Int<129> add_sum_lo_ba = AddCarry<129>(mag_b, Int<129>(~mag_a.at<127, 0>()), true);
        Int<129> add_sum_lo = add_op_add ? add_sum_lo_add
                            : (add_op_ab ? add_sum_lo_ab : add_sum_lo_ba);

        add_sum_seg_lo.setnext(add_sum_lo.at<127, 0>());
        add_sum_carry_q.setnext(static_cast<bool>(add_sum_lo.at<128>()));
        state.setnext<1>(FPUA_ADD_SUM1);
    }

    else if (state == FPUA_ADD_SUM1) {
        // Bits [191:128] then [223:192]; the second segment carries out of the
        // first, exactly like the reference segment adders.
        Int<65> mag_a64 = add_mag_a_q.get().at<191, 128>();
        Int<65> mag_b64 = add_mag_b_q.get().at<191, 128>();
        Int<65> add_seg64_add = AddCarry<65>(mag_a64, mag_b64, add_sum_carry_q.get());
        Int<65> add_seg64_ab = AddCarry<65>(mag_a64, Int<65>(~mag_b64.at<63, 0>()), add_sum_carry_q.get());
        Int<65> add_seg64_ba = AddCarry<65>(mag_b64, Int<65>(~mag_a64.at<63, 0>()), add_sum_carry_q.get());
        Int<65> add_seg64 = add_op_add ? add_seg64_add
                            : (add_op_ab ? add_seg64_ab : add_seg64_ba);

        Int<33> mag_a32 = add_mag_a_q.get().at<223, 192>();
        Int<33> mag_b32 = add_mag_b_q.get().at<223, 192>();
        Int<33> add_seg32_add = AddCarry<33>(mag_a32, mag_b32, static_cast<bool>(add_seg64.at<64>()));
        Int<33> add_seg32_ab = AddCarry<33>(mag_a32, Int<33>(~mag_b32.at<31, 0>()), static_cast<bool>(add_seg64.at<64>()));
        Int<33> add_seg32_ba = AddCarry<33>(mag_b32, Int<33>(~mag_a32.at<31, 0>()), static_cast<bool>(add_seg64.at<64>()));
        Int<33> add_seg32 = add_op_add ? add_seg32_add
                            : (add_op_ab ? add_seg32_ab : add_seg32_ba);

        add_sum_seg_64.setnext(add_seg64.at<63, 0>());
        add_sum_seg_32.setnext(add_seg32.at<31, 0>());
        add_sum_carry_q.setnext(static_cast<bool>(add_seg32.at<32>()));
        state.setnext<1>(FPUA_ADD_SUM2);
    }

    else if (state == FPUA_ADD_SUM2) {
        Int<17> mag_a16 = add_mag_a_q.get().at<239, 224>();
        Int<17> mag_b16 = add_mag_b_q.get().at<239, 224>();
        Int<17> add_seg16_add = AddCarry<17>(mag_a16, mag_b16, add_sum_carry_q.get());
        Int<17> add_seg16_ab = AddCarry<17>(mag_a16, Int<17>(~mag_b16.at<15, 0>()), add_sum_carry_q.get());
        Int<17> add_seg16_ba = AddCarry<17>(mag_b16, Int<17>(~mag_a16.at<15, 0>()), add_sum_carry_q.get());
        Int<17> add_seg16 = add_op_add ? add_seg16_add
                            : (add_op_ab ? add_seg16_ab : add_seg16_ba);

        add_sum_seg_16.setnext(add_seg16.at<15, 0>());
        add_sum_carry_q.setnext(static_cast<bool>(add_seg16.at<16>()));
        state.setnext<1>(FPUA_ADD_SUM3);
    }

    else if (state == FPUA_ADD_SUM3) {
        Int<9> mag_a8 = add_mag_a_q.get().at<247, 240>();
        Int<9> mag_b8 = add_mag_b_q.get().at<247, 240>();
        Int<9> add_seg8a_add = AddCarry<9>(mag_a8, mag_b8, add_sum_carry_q.get());
        Int<9> add_seg8a_ab = AddCarry<9>(mag_a8, Int<9>(~mag_b8.at<7, 0>()), add_sum_carry_q.get());
        Int<9> add_seg8a_ba = AddCarry<9>(mag_b8, Int<9>(~mag_a8.at<7, 0>()), add_sum_carry_q.get());
        Int<9> add_seg8a = add_op_add ? add_seg8a_add
                            : (add_op_ab ? add_seg8a_ab : add_seg8a_ba);

        add_sum_seg_8a.setnext(add_seg8a.at<7, 0>());
        add_sum_carry_q.setnext(static_cast<bool>(add_seg8a.at<8>()));
        state.setnext<1>(FPUA_ADD_SUM4);
    }

    else if (state == FPUA_ADD_SUM4) {
        // The carry out of bit 255 is dropped, as in the reference.
        Int<9> mag_a8 = add_mag_a_q.get().at<255, 248>();
        Int<9> mag_b8 = add_mag_b_q.get().at<255, 248>();
        Int<9> add_seg8b_add = AddCarry<9>(mag_a8, mag_b8, add_sum_carry_q.get());
        Int<9> add_seg8b_ab = AddCarry<9>(mag_a8, Int<9>(~mag_b8.at<7, 0>()), add_sum_carry_q.get());
        Int<9> add_seg8b_ba = AddCarry<9>(mag_b8, Int<9>(~mag_a8.at<7, 0>()), add_sum_carry_q.get());
        Int<9> add_seg8b = add_op_add ? add_seg8b_add
                            : (add_op_ab ? add_seg8b_ab : add_seg8b_ba);

        add_sum_seg_8b.setnext(add_seg8b.at<7, 0>());
        state.setnext<1>(FPUA_ADD_SUM5);
    }

    else if (state == FPUA_ADD_SUM5) {
        // arith_out drives the stored response and returns to IDLE.
    }

    else if (state == FPUA_MUL_PRODUCT) {
        mul_fma.setnext(false);
        mul_accum.setnext(Int<106>(0));
        mul_a_index.setnext(0U);
        mul_b_index.setnext(0U);
        if (!fpuarith_mul_is_special(a_q.get(), b_q.get())) state.setnext<1>(FPUA_MUL_TERM);
    }

    else if (state == FPUA_MUL_TERM) {
        // One 16x16 partial product per cycle, as in the reference.
        Int<16> a_chunk = fpuarith_sig_chunk(a_q.get().significand.to<uint64_t>(), mul_a_index);
        Int<16> b_chunk = fpuarith_sig_chunk(b_q.get().significand.to<uint64_t>(), mul_b_index);
        Int<32> term = a_chunk * b_chunk;
        uint32_t mul_term = term.to<uint32_t>();
        mul_term_q.setnext(mul_term);
        state.setnext<1>(FPUA_MUL_SHIFT);
    }

    else if (state == FPUA_MUL_SHIFT) {
        // .get() is required: Int<N>(<register>) cannot use the integral
        // constructor, so it silently falls back to Int(bool) and turns every
        // non-zero index into 1.
        Int<8> mulaindex = Int<8>(mul_a_index.get());
        Int<8> mulbindex = Int<8>(mul_b_index.get());
        Int<32> mulindex = Int<32>(mulaindex + mulbindex);
        Int<32> mul_shift = mulindex << 4U;
        Int<128> mul_term_shifted = Int<128>(mul_term_q.get()) << mul_shift;
        mul_term_shifted_q.setnext(mul_term_shifted.at<105, 0>());
        mul_term_hi_q.setnext(mul_term_shifted.at<105, 53>());
        state.setnext<1>(FPUA_MUL_ACC_LO);
    }

    else if (state == FPUA_MUL_ACC_LO) {
        // Widen before adding so bit 53 carries into the high half.
        Int<54> mul_low_sum = Int<54>(mul_accum.get().at<52, 0>())
                            + Int<54>(mul_term_shifted_q.get().at<52, 0>());
        Int<106> next = mul_accum.get();
        next.at<52, 0>() = mul_low_sum.at<52, 0>();
        mul_accum.setnext(next);
        mul_carry_q.setnext(static_cast<bool>(mul_low_sum.at<53>()));
        state.setnext<1>(FPUA_MUL_ACC_HI);
    }

    else if (state == FPUA_MUL_ACC_HI) {
        Int<106> next = mul_accum.get();

        Int<53> accum_hi = next.at<105, 53>();
        Int<53> term_hi = mul_term_hi_q.get();
        Int<53> sum_hi = AddCarry<53>(
            accum_hi,
            term_hi,
            mul_carry_q.get()
        );
        next.at<105, 53>() = sum_hi;

        mul_accum.setnext(next);

        if (mul_a_index == 3U && mul_b_index == 3U) {
            state.setnext<1>(FPUA_MUL_DONE);
        } else if (mul_b_index != 3U) {
            mul_b_index.setnext(static_cast<uint8_t>(mul_b_index + 1U));
            state.setnext<1>(FPUA_MUL_TERM);
        } else {
            mul_b_index.setnext(0U);
            mul_a_index.setnext(static_cast<uint8_t>(mul_a_index + 1U));
            state.setnext<1>(FPUA_MUL_TERM);
        }
    }

    else if (state == FPUA_MUL_DONE) {
        if (mul_fma) {
            fma_product_value.setnext(mul_accum.get());
            state.setnext<1>(FPUA_FMA_SPECIAL);
        }
    }

    else if (state == FPUA_FMA_PRODUCT) {
        mul_fma.setnext(true);
        mul_accum.setnext(Int<106>(0));
        mul_a_index.setnext(0U);
        mul_b_index.setnext(0U);
        bool fma_product_sign = (a_q.get().sign != b_q.get().sign) != neg_product_q;
        bool fma_c_sign = c_q.get().sign != neg_c_q;
        if (!fpuarith_fma_is_special(a_q.get(), b_q.get(), c_q.get(),
                                     fma_product_sign, fma_c_sign))
            state.setnext<1>(FPUA_MUL_TERM);
    }

    else if (state == FPUA_FMA_SPECIAL) {
        // The product register value is only consumed from here on, so the
        // class check never chains into exponent math.
        int32_t fma_product_scale = a_q.get().exponent + b_q.get().exponent - (d_q ? 104 : 46);
        int32_t fma_c_scale = c_q.get().exponent - (d_q ? 52 : 23);
        int32_t fma_common_scale = (fma_product_scale >= fma_c_scale)
            ? fma_product_scale : fma_c_scale;
        fma_product_scale_q.setnext(fma_product_scale);
        fma_c_scale_q.setnext(fma_c_scale);
        fma_product_sign_q.setnext((a_q.get().sign != b_q.get().sign) != neg_product_q);
        fma_c_sign_q.setnext(c_q.get().sign != neg_c_q);
        fma_round_scale_q.setnext(fma_common_scale - 128);
        state.setnext<1>(FPUA_FMA_SCALE0);
    }

    else if (state == FPUA_FMA_SCALE0) {
        int32_t fma_product_scale = a_q.get().exponent + b_q.get().exponent - (d_q ? 104 : 46);
        int32_t fma_c_scale = c_q.get().exponent - (d_q ? 52 : 23);
        fma_common_scale_q.setnext((fma_product_scale >= fma_c_scale)
                                       ? fma_product_scale : fma_c_scale);
        state.setnext<1>(FPUA_FMA_SCALE1);
    }

    else if (state == FPUA_FMA_SCALE1) {
        fma_align_amt_p.setnext(fma_common_scale_q - fma_product_scale_q);
        fma_align_amt_c.setnext(fma_common_scale_q - fma_c_scale_q);
        state.setnext<1>(FPUA_FMA_ALIGN_P);
    }

    else if (state == FPUA_FMA_ALIGN_P) {
        uint32_t fma_shift_amt_p =
            (fma_align_amt_p >= 0) ? static_cast<uint32_t>(fma_align_amt_p) : 0U;
        fma_product_mag.setnext(fpu_shift_right_jam_256(
            Int<256>(fma_product_value.get()) << 128U, fma_shift_amt_p));
        state.setnext<1>(FPUA_FMA_ALIGN_C);
    }

    else if (state == FPUA_FMA_ALIGN_C) {
        uint32_t fma_shift_amt_c =
            (fma_align_amt_c >= 0) ? static_cast<uint32_t>(fma_align_amt_c) : 0U;
        fma_c_mag.setnext(fpu_shift_right_jam_256(
            Int<256>(c_q.get().significand) << 128U, fma_shift_amt_c));
        state.setnext<1>(FPUA_FMA_CMP);
    }

    else if (state == FPUA_FMA_CMP) {
        fma_sum_sel_q.setnext((fma_product_sign_q == fma_c_sign_q) ? 0U
            : ((fma_product_mag.get() >= fma_c_mag.get()) ? 1U : 2U));
        state.setnext<1>(FPUA_FMA_SUM0);
    }

    else if (state == FPUA_FMA_SUM0) {
        // Three candidate results, selected like the reference unique case,
        // each computed by its own adder (see the add/sub ladder above).
        Int<129> product_mag = fma_product_mag.get().at<127, 0>();
        Int<129> c_mag = fma_c_mag.get().at<127, 0>();
        Int<129> fma_sum_lo_add = AddCarry<129>(product_mag, c_mag, false);
        Int<129> fma_sum_lo_ab = AddCarry<129>(product_mag, Int<129>(~c_mag.at<127, 0>()), true);
        Int<129> fma_sum_lo_ba = AddCarry<129>(c_mag, Int<129>(~product_mag.at<127, 0>()), true);
        Int<129> fma_sum_lo = fma_op_add ? fma_sum_lo_add
                            : (fma_op_pc ? fma_sum_lo_ab : fma_sum_lo_ba);

        fma_sum_seg_lo.setnext(fma_sum_lo.at<127, 0>());
        fma_sum_carry_q.setnext(static_cast<bool>(fma_sum_lo.at<128>()));
        fma_sum_q_eq_zero.setnext(fma_product_mag.get() == fma_c_mag.get());
        state.setnext<1>(FPUA_FMA_SUM1);
    }

    else if (state == FPUA_FMA_SUM1) {
        Int<65> product_mag64 = fma_product_mag.get().at<191, 128>();
        Int<65> c_mag64 = fma_c_mag.get().at<191, 128>();
        Int<65> fma_seg64_add = AddCarry<65>(product_mag64, c_mag64, fma_sum_carry_q.get());
        Int<65> fma_seg64_ab = AddCarry<65>(product_mag64, Int<65>(~c_mag64.at<63, 0>()), fma_sum_carry_q.get());
        Int<65> fma_seg64_ba = AddCarry<65>(c_mag64, Int<65>(~product_mag64.at<63, 0>()), fma_sum_carry_q.get());
        Int<65> fma_seg64 = fma_op_add ? fma_seg64_add
                            : (fma_op_pc ? fma_seg64_ab : fma_seg64_ba);

        Int<33> product_mag32 = fma_product_mag.get().at<223, 192>();
        Int<33> c_mag32 = fma_c_mag.get().at<223, 192>();
        Int<33> fma_seg32_add = AddCarry<33>(product_mag32, c_mag32, static_cast<bool>(fma_seg64.at<64>()));
        Int<33> fma_seg32_ab = AddCarry<33>(product_mag32, Int<33>(~c_mag32.at<31, 0>()), static_cast<bool>(fma_seg64.at<64>()));
        Int<33> fma_seg32_ba = AddCarry<33>(c_mag32, Int<33>(~product_mag32.at<31, 0>()), static_cast<bool>(fma_seg64.at<64>()));
        Int<33> fma_seg32 = fma_op_add ? fma_seg32_add
                            : (fma_op_pc ? fma_seg32_ab : fma_seg32_ba);

        fma_sum_seg_64.setnext(fma_seg64.at<63, 0>());
        fma_sum_seg_32.setnext(fma_seg32.at<31, 0>());
        fma_sum_carry_q.setnext(static_cast<bool>(fma_seg32.at<32>()));
        state.setnext<1>(FPUA_FMA_SUM2);
    }

    else if (state == FPUA_FMA_SUM2) {
        Int<17> product_mag16 = fma_product_mag.get().at<239, 224>();
        Int<17> c_mag16 = fma_c_mag.get().at<239, 224>();
        Int<17> fma_seg16_add = AddCarry<17>(product_mag16, c_mag16, fma_sum_carry_q.get());
        Int<17> fma_seg16_ab = AddCarry<17>(product_mag16, Int<17>(~c_mag16.at<15, 0>()), fma_sum_carry_q.get());
        Int<17> fma_seg16_ba = AddCarry<17>(c_mag16, Int<17>(~product_mag16.at<15, 0>()), fma_sum_carry_q.get());
        Int<17> fma_seg16 = fma_op_add ? fma_seg16_add
                            : (fma_op_pc ? fma_seg16_ab : fma_seg16_ba);

        fma_sum_seg_16.setnext(fma_seg16.at<15, 0>());
        fma_sum_carry_q.setnext(static_cast<bool>(fma_seg16.at<16>()));
        state.setnext<1>(FPUA_FMA_SUM3);
    }

    else if (state == FPUA_FMA_SUM3) {
        Int<9> product_mag8 = fma_product_mag.get().at<247, 240>();
        Int<9> c_mag8 = fma_c_mag.get().at<247, 240>();
        Int<9> fma_seg8a_add = AddCarry<9>(product_mag8, c_mag8, fma_sum_carry_q.get());
        Int<9> fma_seg8a_ab = AddCarry<9>(product_mag8, Int<9>(~c_mag8.at<7, 0>()), fma_sum_carry_q.get());
        Int<9> fma_seg8a_ba = AddCarry<9>(c_mag8, Int<9>(~product_mag8.at<7, 0>()), fma_sum_carry_q.get());
        Int<9> fma_seg8a = fma_op_add ? fma_seg8a_add
                            : (fma_op_pc ? fma_seg8a_ab : fma_seg8a_ba);

        fma_sum_seg_8a.setnext(fma_seg8a.at<7, 0>());
        fma_sum_carry_q.setnext(static_cast<bool>(fma_seg8a.at<8>()));
        state.setnext<1>(FPUA_FMA_SUM4);
    }

    else if (state == FPUA_FMA_SUM4) {
        // The carry out of bit 255 is dropped, as in the reference.
        Int<9> product_mag8 = fma_product_mag.get().at<255, 248>();
        Int<9> c_mag8 = fma_c_mag.get().at<255, 248>();
        Int<9> fma_seg8b_add = AddCarry<9>(product_mag8, c_mag8, fma_sum_carry_q.get());
        Int<9> fma_seg8b_ab = AddCarry<9>(product_mag8, Int<9>(~c_mag8.at<7, 0>()), fma_sum_carry_q.get());
        Int<9> fma_seg8b_ba = AddCarry<9>(c_mag8, Int<9>(~product_mag8.at<7, 0>()), fma_sum_carry_q.get());
        Int<9> fma_seg8b = fma_op_add ? fma_seg8b_add
                            : (fma_op_pc ? fma_seg8b_ab : fma_seg8b_ba);

        fma_sum_seg_8b.setnext(fma_seg8b.at<7, 0>());
        state.setnext<1>(FPUA_FMA_SUM5);
    }

    else if (state == FPUA_FMA_SUM5) {
        // arith_out drives the stored response and returns to IDLE.
    }

    // Reference case default: an encoding outside the pipeline states (IDLE
    // and ADD_PREP..FMA_SUM5 are the used ones) returns to IDLE.
    else {
        state.setnext<1>(FPUA_IDLE);
    }

}
