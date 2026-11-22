#pragma once

#include <cstdint>
#include <defhelper.hpp>

CONFIG(CORE_MUL_LATENCY, 52);
CONFIG(CORE_DIV_LATENCY, 68);

CONFIG(FP_RM_RNE, 0);
CONFIG(FP_RM_RTZ, 1);
CONFIG(FP_RM_RDN, 2);
CONFIG(FP_RM_RUP, 3);
CONFIG(FP_RM_RMM, 4);
CONFIG(FP_RM_DYN, 7);

CONFIG(FP_FFLAG_NX, 1);
CONFIG(FP_FFLAG_UF, 2);
CONFIG(FP_FFLAG_OF, 4);
CONFIG(FP_FFLAG_DZ, 8);
CONFIG(FP_FFLAG_NV, 16);

STRUCT(FpuUnpacked) {
    bool sign;
    bool zero;
    bool subnormal;
    bool inf;
    bool nan;
    bool snan;
    int32_t exponent;
    Int<64> significand;
    uint64_t raw;
};

STRUCT(FpuResult) {
    uint64_t value;
    uint8_t flags;
};

STRUCT(FpuDivSqrtPreparation) {
    bool immediate;
    FpuResult result;
    bool square_root;
    bool sign;
    Int<64> significand_a;
    Int<64> significand_b;
    int32_t scale;
};

// Operand/request/result types shared by FPU.hpp and FPUArithmetic.hpp.
// FpuUnpacked doubles as the arithmetic operand (the subnormal field is
// ignored by the arithmetic pipeline, exactly like the SV packed struct).
STRUCT(FpuArithRequest) {
    FpuUnpacked a;
    FpuUnpacked b;
    FpuUnpacked c;
    uint8_t arith_class;
    bool is_double;
    bool negate_product;
    bool negate_c;
    uint8_t rm;
};

STRUCT(FpuArithResult) {
    bool direct;
    uint64_t value;
    uint8_t flags;
    bool sign;
    Int<256> magnitude;
    int32_t scale;
};

HELPER() {
inline uint8_t fpu_effective_rm(uint8_t rm, uint8_t frm) {
    uint8_t selected = (rm == FP_RM_DYN) ? frm : rm;
    return (selected <= FP_RM_RMM) ? selected : static_cast<uint8_t>(FP_RM_RNE);
}

inline uint64_t fpu_box(uint64_t raw, bool is_double) {
    return is_double ? raw : (raw | 0xffffffff00000000ULL);
}

inline uint64_t fpu_canonical_nan(bool is_double) {
    return is_double ? 0x7ff8000000000000ULL : 0xffffffff7fc00000ULL;
}

inline uint64_t fpu_infinity(bool sign, bool is_double) {
    if (is_double) return (sign ? 0x8000000000000000ULL : 0ULL) | 0x7ff0000000000000ULL;
    return 0xffffffff00000000ULL | (sign ? 0x80000000ULL : 0ULL) | 0x7f800000ULL;
}

inline uint64_t fpu_zero(bool sign, bool is_double) {
    if (is_double) return sign ? 0x8000000000000000ULL : 0ULL;
    return 0xffffffff00000000ULL | (sign ? 0x80000000ULL : 0ULL);
}

inline FpuResult fpu_make_result(uint64_t value, uint8_t flags) {
    FpuResult out;
    out.value = value;
    out.flags = flags;
    return out;
}

inline FpuUnpacked fpu_unpack(uint64_t boxed, bool is_double) {
    FpuUnpacked value;
    value.sign = false;
    value.zero = false;
    value.subnormal = false;
    value.inf = false;
    value.nan = false;
    value.snan = false;
    value.exponent = 0;
    value.significand = 0;
    value.raw = boxed;
    bool bad_box = !is_double && ((boxed >> 32) != 0xffffffffULL);
    uint64_t raw = is_double ? boxed : (boxed & 0xffffffffULL);
    if (bad_box) raw = 0x7fc00000ULL;
    value.raw = raw;
    value.sign = is_double ? ((raw >> 63) != 0ULL) : (((raw >> 31) & 1ULL) != 0ULL);
    if (is_double) {
        uint32_t exp_field = static_cast<uint32_t>((raw >> 52) & 0x7ffULL);
        uint64_t fraction = raw & 0x000fffffffffffffULL;
        value.zero = exp_field == 0U && fraction == 0ULL;
        value.subnormal = exp_field == 0U && fraction != 0ULL;
        value.inf = exp_field == 0x7ffU && fraction == 0ULL;
        value.nan = exp_field == 0x7ffU && fraction != 0ULL;
        value.snan = value.nan && ((fraction & 0x0008000000000000ULL) == 0ULL);
        value.exponent = (exp_field == 0U) ? -1022 : static_cast<int32_t>(exp_field) - 1023;
        value.significand = (exp_field == 0U) ? fraction : (fraction | 0x0010000000000000ULL);
    } else {
        uint32_t raw32 = static_cast<uint32_t>(raw);
        uint32_t exp_field = (raw32 >> 23) & 0xffU;
        uint32_t fraction = raw32 & 0x007fffffU;
        value.zero = exp_field == 0U && fraction == 0U;
        value.subnormal = exp_field == 0U && fraction != 0U;
        value.inf = exp_field == 0xffU && fraction == 0U;
        value.nan = exp_field == 0xffU && fraction != 0U;
        value.snan = value.nan && ((fraction & 0x00400000U) == 0U);
        value.exponent = (exp_field == 0U) ? -126 : static_cast<int32_t>(exp_field) - 127;
        value.significand = (exp_field == 0U) ? fraction : (fraction | 0x00800000U);
    }
    return value;
}

inline bool fpu_any_256(const Int<256> &value) {
    return ReduceOr(value);
}

// Extract one 64-bit limb of a 256-bit vector (index 0 = least significant).
inline uint64_t fpu_limb256(const Int<256> &value, uint32_t index) {
    if (index == 0U) return Int<64>(value.at<63, 0>()).to<uint64_t>();
    if (index == 1U) return Int<64>(value.at<127, 64>()).to<uint64_t>();
    if (index == 2U) return Int<64>(value.at<191, 128>()).to<uint64_t>();
    return Int<64>(value.at<255, 192>()).to<uint64_t>();
}

inline Int<128> fpu_make128(uint64_t high, uint64_t low) {
    return Cat(Int<64>(high), Int<64>(low));
}

// 64-bit limb add with carry-in; carry_out receives the bit-64 carry.
inline uint64_t fpu_limb_add(uint64_t a, uint64_t b, bool subtract, bool carry_in,
                             bool &carry_out) {
    uint64_t bp = subtract ? (0ULL - 1ULL - b) : b;
    uint64_t sum = a + bp + (carry_in ? 1ULL : 0ULL);
    carry_out = (sum < a) || (carry_in && sum == a);
    return sum;
}

// Index of the highest set bit (0 for an all-zero vector), matching the
// 16x16/8/4/2/1 multiplexer tree of the reference packer.
inline uint32_t fpu_highest_set_bit_256(const Int<256> &value) {
    uint64_t w0 = fpu_limb256(value, 0U);
    uint64_t w1 = fpu_limb256(value, 1U);
    uint64_t w2 = fpu_limb256(value, 2U);
    uint64_t w3 = fpu_limb256(value, 3U);
    uint32_t base = 0U;
    uint64_t word = w0;
    if (w3 != 0ULL) { base = 192U; word = w3; }
    else if (w2 != 0ULL) { base = 128U; word = w2; }
    else if (w1 != 0ULL) { base = 64U; word = w1; }
    uint32_t offset = 0U;
    if ((word >> 32U) != 0ULL) { offset = offset + 32U; word = word >> 32U; }
    if ((word >> 16U) != 0ULL) { offset = offset + 16U; word = word >> 16U; }
    if ((word >> 8U) != 0ULL) { offset = offset + 8U; word = word >> 8U; }
    if ((word >> 4U) != 0ULL) { offset = offset + 4U; word = word >> 4U; }
    if ((word >> 2U) != 0ULL) { offset = offset + 2U; word = word >> 2U; }
    if ((word >> 1U) != 0ULL) { offset = offset + 1U; }
    return base + offset;
}

// OR of the low `count` bits of four 64-bit limbs (limb 0 least significant).
inline bool fpu_low_bits_any_u64(uint64_t w0, uint64_t w1, uint64_t w2, uint64_t w3,
                                 uint32_t count) {
    if (count == 0U) return false;
    if (count >= 256U) return (w0 | w1 | w2 | w3) != 0ULL;
    bool any = false;
    uint32_t full_words = count >> 6U;
    uint32_t remainder = count & 63U;
    if (full_words > 0U) any = any || (w0 != 0ULL);
    if (full_words > 1U) any = any || (w1 != 0ULL);
    if (full_words > 2U) any = any || (w2 != 0ULL);
    if (remainder != 0U) {
        uint64_t mask = (1ULL << remainder) - 1ULL;
        uint64_t word = (full_words == 0U) ? w0 :
                        (full_words == 1U) ? w1 :
                        (full_words == 2U) ? w2 : w3;
        any = any || ((word & mask) != 0ULL);
    }
    return any;
}

inline bool fpu_low_bits_any_256(const Int<256> &value, uint32_t count) {
    if (count == 0U) return false;
    if (count >= 256U) return ReduceOr(value);
    return ReduceOr(value << (256U - count));
}

inline uint32_t fpu_msb_256(const Int<256> &value) {
    uint32_t base = 0;
    Int<64> word = value.at<63, 0>();
    if (ReduceOr(value.at<255, 192>())) { base = 192U; word = value.at<255, 192>(); }
    else if (ReduceOr(value.at<191, 128>())) { base = 128U; word = value.at<191, 128>(); }
    else if (ReduceOr(value.at<127, 64>())) { base = 64U; word = value.at<127, 64>(); }
    uint32_t offset = 0;
    if (ReduceOr(word.at<63, 32>())) { word = word >> 32U; offset = offset + 32U; }
    if (ReduceOr(word.at<31, 16>())) { word = word >> 16U; offset = offset + 16U; }
    if (ReduceOr(word.at<15, 8>())) { word = word >> 8U; offset = offset + 8U; }
    if (ReduceOr(word.at<7, 4>())) { word = word >> 4U; offset = offset + 4U; }
    if (ReduceOr(word.at<3, 2>())) { word = word >> 2U; offset = offset + 2U; }
    if (static_cast<bool>(word.at<1>())) offset = offset + 1U;
    return base + offset;
}

inline Int<256> fpu_shift_right_jam_256(const Int<256> &value, uint32_t amount) {
    if (amount == 0U) return value;
    bool sticky = fpu_low_bits_any_256(value, amount);
    Int<256> shifted = (amount < 256U) ? (value >> amount) : Int<256>(0);
    if (sticky) shifted.at<0>() = true;
    return shifted;
}

inline FpuResult fpu_round_pack(bool sign, Int<256> magnitude, int32_t scale,
                                bool is_double, uint8_t rm) {
    if (!fpu_any_256(magnitude)) return fpu_make_result(fpu_zero(sign, is_double), 0);
    uint32_t precision = is_double ? 53U : 24U;
    uint32_t fraction_bits = precision - 1U;
    int32_t emin = is_double ? -1022 : -126;
    int32_t emax = is_double ? 1023 : 127;
    int32_t bias = is_double ? 1023 : 127;
    uint32_t msb = fpu_msb_256(magnitude);
    int32_t exponent = scale + static_cast<int32_t>(msb);
    int32_t target_scale = (exponent >= emin) ?
        (exponent - static_cast<int32_t>(fraction_bits)) :
        (emin - static_cast<int32_t>(fraction_bits));
    int32_t signed_shift = target_scale - scale;
    if (signed_shift < 0) {
        magnitude = magnitude << static_cast<uint32_t>(-signed_shift);
        scale = target_scale;
        signed_shift = 0;
    }
    uint32_t shift = static_cast<uint32_t>(signed_shift);
    Int<256> rounded = (shift < 256U) ? (magnitude >> shift) : Int<256>(0);
    bool inexact = false;
    bool guard = false;
    bool sticky = false;
    if (shift != 0U) {
        if (shift <= 256U) guard = static_cast<bool>(magnitude.pick(shift - 1U));
        sticky = fpu_low_bits_any_256(magnitude, shift - 1U);
        inexact = guard || sticky;
    }
    bool increment = false;
    if (rm == FP_RM_RNE) increment = guard && (sticky || static_cast<bool>(rounded.at<0>()));
    else if (rm == FP_RM_RDN) increment = sign && inexact;
    else if (rm == FP_RM_RUP) increment = !sign && inexact;
    else if (rm == FP_RM_RMM) increment = guard;
    if (increment) rounded = rounded + Int<256>(1);
    if (static_cast<bool>(rounded.pick(precision))) {
        rounded = rounded >> 1U;
        exponent = exponent + 1;
    }
    if (exponent > emax) {
        bool to_infinity = rm == FP_RM_RNE || rm == FP_RM_RMM ||
                           (rm == FP_RM_RUP && !sign) || (rm == FP_RM_RDN && sign);
        uint64_t result;
        if (to_infinity) result = fpu_infinity(sign, is_double);
        else if (is_double) result = (sign ? 0x8000000000000000ULL : 0ULL) | 0x7fefffffffffffffULL;
        else result = 0xffffffff00000000ULL | (sign ? 0x80000000ULL : 0ULL) | 0x7f7fffffULL;
        return fpu_make_result(result, static_cast<uint8_t>(FP_FFLAG_OF | FP_FFLAG_NX));
    }
    bool normal = static_cast<bool>(rounded.pick(fraction_bits));
    bool tiny_after_rounding = !normal;
    uint8_t flags = inexact ? static_cast<uint8_t>(FP_FFLAG_NX) : 0U;
    if (tiny_after_rounding && inexact) flags = static_cast<uint8_t>(flags | FP_FFLAG_UF);
    if (is_double) {
        uint64_t fraction = Int<52>(rounded.at<51, 0>()).to<uint64_t>();
        uint64_t exp_field = normal ? static_cast<uint64_t>((exponent < emin ? emin : exponent) + bias) : 0ULL;
        return fpu_make_result((sign ? 0x8000000000000000ULL : 0ULL) | (exp_field << 52) | fraction, flags);
    }
    uint64_t fraction = Int<23>(rounded.at<22, 0>()).to<uint64_t>();
    uint64_t exp_field = normal ? static_cast<uint64_t>((exponent < emin ? emin : exponent) + bias) : 0ULL;
    uint64_t raw = (sign ? 0x80000000ULL : 0ULL) | (exp_field << 23) | fraction;
    return fpu_make_result(fpu_box(raw, false), flags);
}

inline Int<256> fpu_align_significand(Int<64> sig, uint32_t right_shift) {
    return fpu_shift_right_jam_256(Int<256>(sig) << 128U, right_shift);
}

inline FpuResult fpu_add_unpacked(FpuUnpacked a, FpuUnpacked b, bool is_double, uint8_t rm) {
    if (a.nan || b.nan) return fpu_make_result(fpu_canonical_nan(is_double),
        (a.snan || b.snan) ? static_cast<uint8_t>(FP_FFLAG_NV) : 0U);
    if (a.inf && b.inf && a.sign != b.sign) return fpu_make_result(fpu_canonical_nan(is_double), FP_FFLAG_NV);
    if (a.inf) return fpu_make_result(fpu_infinity(a.sign, is_double), 0);
    if (b.inf) return fpu_make_result(fpu_infinity(b.sign, is_double), 0);
    if (a.zero && b.zero) return fpu_make_result(fpu_zero((a.sign == b.sign) ? a.sign : (rm == FP_RM_RDN), is_double), 0);
    if (a.zero) return fpu_make_result(fpu_box(b.raw, is_double), 0);
    if (b.zero) return fpu_make_result(fpu_box(a.raw, is_double), 0);
    int32_t precision = is_double ? 53 : 24;
    int32_t scale_a = a.exponent - (precision - 1);
    int32_t scale_b = b.exponent - (precision - 1);
    int32_t common_base = (scale_a >= scale_b) ? scale_a : scale_b;
    Int<256> mag_a = fpu_align_significand(a.significand, static_cast<uint32_t>(common_base - scale_a));
    Int<256> mag_b = fpu_align_significand(b.significand, static_cast<uint32_t>(common_base - scale_b));
    Int<256> sum;
    bool sign;
    if (a.sign == b.sign) { sum = mag_a + mag_b; sign = a.sign; }
    else if (mag_a >= mag_b) { sum = mag_a - mag_b; sign = a.sign; }
    else { sum = mag_b - mag_a; sign = b.sign; }
    if (!fpu_any_256(sum)) sign = rm == FP_RM_RDN;
    return fpu_round_pack(sign, sum, common_base - 128, is_double, rm);
}

inline FpuResult fpu_mul_unpacked(FpuUnpacked a, FpuUnpacked b, bool is_double, uint8_t rm) {
    bool sign = a.sign != b.sign;
    if (a.snan || b.snan) return fpu_make_result(fpu_canonical_nan(is_double), FP_FFLAG_NV);
    if (a.nan || b.nan) return fpu_make_result(fpu_canonical_nan(is_double), 0);
    if ((a.inf && b.zero) || (a.zero && b.inf)) return fpu_make_result(fpu_canonical_nan(is_double), FP_FFLAG_NV);
    if (a.inf || b.inf) return fpu_make_result(fpu_infinity(sign, is_double), 0);
    if (a.zero || b.zero) return fpu_make_result(fpu_zero(sign, is_double), 0);
    int32_t precision = is_double ? 53 : 24;
    Int<128> product = a.significand * b.significand;
    return fpu_round_pack(sign, Int<256>(product),
                          a.exponent + b.exponent - 2 * (precision - 1), is_double, rm);
}

inline FpuResult fpu_fma_unpacked(FpuUnpacked a, FpuUnpacked b, FpuUnpacked c,
    bool negate_product, bool negate_c, bool is_double, uint8_t rm) {
    bool product_sign = (a.sign != b.sign) != negate_product;
    c.sign = c.sign != negate_c;
    bool invalid_product = (a.inf && b.zero) || (a.zero && b.inf);
    if (a.snan || b.snan || c.snan || invalid_product)
        return fpu_make_result(fpu_canonical_nan(is_double), FP_FFLAG_NV);
    if (a.nan || b.nan || c.nan) return fpu_make_result(fpu_canonical_nan(is_double), 0);
    bool product_inf = a.inf || b.inf;
    if (product_inf && c.inf && product_sign != c.sign)
        return fpu_make_result(fpu_canonical_nan(is_double), FP_FFLAG_NV);
    if (product_inf) return fpu_make_result(fpu_infinity(product_sign, is_double), 0);
    if (c.inf) return fpu_make_result(fpu_infinity(c.sign, is_double), 0);
    int32_t precision = is_double ? 53 : 24;
    Int<128> product = a.significand * b.significand;
    int32_t product_scale = a.exponent + b.exponent - 2 * (precision - 1);
    int32_t c_scale = c.exponent - (precision - 1);
    int32_t common_base = (product_scale >= c_scale) ? product_scale : c_scale;
    Int<256> product_mag = fpu_shift_right_jam_256(Int<256>(product) << 128U,
        static_cast<uint32_t>(common_base - product_scale));
    Int<256> c_mag = fpu_shift_right_jam_256(Int<256>(c.significand) << 128U,
        static_cast<uint32_t>(common_base - c_scale));
    Int<256> sum;
    bool sign;
    if (product_sign == c.sign) { sum = product_mag + c_mag; sign = product_sign; }
    else if (product_mag >= c_mag) { sum = product_mag - c_mag; sign = product_sign; }
    else { sum = c_mag - product_mag; sign = c.sign; }
    if (!fpu_any_256(sum)) sign = (product_sign == c.sign) ? product_sign : (rm == FP_RM_RDN);
    return fpu_round_pack(sign, sum, common_base - 128, is_double, rm);
}

inline uint16_t fpu_classify(FpuUnpacked a) {
    if (a.inf) return static_cast<uint16_t>(1U << (a.sign ? 0U : 7U));
    if (a.nan) return static_cast<uint16_t>(1U << (a.snan ? 8U : 9U));
    if (a.zero) return static_cast<uint16_t>(1U << (a.sign ? 3U : 4U));
    if (a.subnormal) return static_cast<uint16_t>(1U << (a.sign ? 2U : 5U));
    return static_cast<uint16_t>(1U << (a.sign ? 1U : 6U));
}

inline bool fpu_less(FpuUnpacked a, FpuUnpacked b, bool is_double) {
    if (a.zero && b.zero) return false;
    if (a.sign != b.sign) return a.sign;
    uint64_t mask = is_double ? 0x7fffffffffffffffULL : 0x7fffffffULL;
    uint64_t raw_a = a.raw & mask;
    uint64_t raw_b = b.raw & mask;
    return a.sign ? (raw_a > raw_b) : (raw_a < raw_b);
}

inline FpuResult fpu_compare(FpuUnpacked a, FpuUnpacked b, uint8_t funct3, bool is_double) {
    bool quiet_compare = funct3 == 2U;
    if (a.nan || b.nan) return fpu_make_result(0,
        (!quiet_compare || a.snan || b.snan) ? static_cast<uint8_t>(FP_FFLAG_NV) : 0U);
    bool equal = (a.zero && b.zero) || a.raw == b.raw;
    bool less = fpu_less(a, b, is_double);
    bool value = (funct3 == 2U) ? equal : ((funct3 == 1U) ? less : (less || equal));
    return fpu_make_result(value ? 1ULL : 0ULL, 0);
}

inline FpuResult fpu_minmax(FpuUnpacked a, FpuUnpacked b, bool is_max, bool is_double) {
    uint8_t flags = (a.snan || b.snan) ? static_cast<uint8_t>(FP_FFLAG_NV) : 0U;
    if (a.nan && b.nan) return fpu_make_result(fpu_canonical_nan(is_double), flags);
    if (a.nan) return fpu_make_result(fpu_box(b.raw, is_double), flags);
    if (b.nan) return fpu_make_result(fpu_box(a.raw, is_double), flags);
    if (a.zero && b.zero) return fpu_make_result(fpu_zero(is_max ? (a.sign && b.sign) : (a.sign || b.sign), is_double), flags);
    bool choose_a = is_max ? fpu_less(b, a, is_double) : fpu_less(a, b, is_double);
    return fpu_make_result(fpu_box(choose_a ? a.raw : b.raw, is_double), flags);
}

inline Int<256> fpu_round_integer_magnitude(Int<256> magnitude, int32_t scale,
                                             bool sign, uint8_t rm, bool &inexact) {
    if (scale >= 0) { inexact = false; return (scale < 256) ? (magnitude << static_cast<uint32_t>(scale)) : Int<256>(0); }
    uint32_t shift = static_cast<uint32_t>(-scale);
    Int<256> integer = (shift < 256U) ? (magnitude >> shift) : Int<256>(0);
    bool guard = false;
    if (shift <= 256U) guard = static_cast<bool>(magnitude.pick(shift - 1U));
    bool sticky = fpu_low_bits_any_256(magnitude, shift - 1U);
    inexact = guard || sticky;
    bool increment = false;
    if (rm == FP_RM_RNE) increment = guard && (sticky || static_cast<bool>(integer.at<0>()));
    else if (rm == FP_RM_RDN) increment = sign && inexact;
    else if (rm == FP_RM_RUP) increment = !sign && inexact;
    else if (rm == FP_RM_RMM) increment = guard;
    if (increment) integer = integer + Int<256>(1);
    return integer;
}

inline FpuResult fpu_float_to_int(FpuUnpacked a, uint8_t int_type, uint8_t rm, bool is_double) {
    bool unsigned_result = int_type == 1U || int_type == 3U;
    bool word_result = int_type == 0U || int_type == 1U;
    uint32_t width = word_result ? 32U : 64U;
    bool invalid = a.nan || a.inf;
    bool inexact = false;
    Int<256> magnitude = 0;
    if (!invalid && !a.zero) {
        int32_t precision = is_double ? 53 : 24;
        int32_t scale = a.exponent - (precision - 1);
        if (scale >= 256) invalid = true;
        else magnitude = fpu_round_integer_magnitude(Int<256>(a.significand), scale, a.sign, rm, inexact);
    }
    Int<256> signed_limit = Int<256>(1) << (width - 1U);
    Int<256> unsigned_limit = (Int<256>(1) << width) - Int<256>(1);
    if (!invalid) {
        if (unsigned_result) { if ((a.sign && fpu_any_256(magnitude)) || magnitude > unsigned_limit) invalid = true; }
        else if ((!a.sign && magnitude >= signed_limit) || (a.sign && magnitude > signed_limit)) invalid = true;
    }
    uint64_t result = 0;
    if (invalid) {
        if (unsigned_result) result = a.sign && !a.nan ? 0ULL : (word_result ? 0xffffffffULL : ~0ULL);
        else if (a.sign && !a.nan) result = word_result ? 0x80000000ULL : 0x8000000000000000ULL;
        else result = word_result ? 0x7fffffffULL : 0x7fffffffffffffffULL;
        inexact = false;
    } else {
        result = Int<64>(magnitude.at<63, 0>()).to<uint64_t>();
        if (a.sign) result = 0ULL - result;
    }
    if (word_result) {
        uint64_t low = result & 0xffffffffULL;
        result = ((low & 0x80000000ULL) != 0ULL) ? (low | 0xffffffff00000000ULL) : low;
    }
    return fpu_make_result(result, invalid ? static_cast<uint8_t>(FP_FFLAG_NV) :
        (inexact ? static_cast<uint8_t>(FP_FFLAG_NX) : 0U));
}

inline FpuResult fpu_int_to_float(uint64_t bits, uint8_t int_type, bool is_double, uint8_t rm) {
    bool unsigned_input = int_type == 1U || int_type == 3U;
    bool word_input = int_type == 0U || int_type == 1U;
    uint64_t mask = word_input ? 0xffffffffULL : ~0ULL;
    uint64_t value = bits & mask;
    uint64_t sign_mask = word_input ? 0x80000000ULL : 0x8000000000000000ULL;
    bool sign = !unsigned_input && ((value & sign_mask) != 0ULL);
    uint64_t magnitude = sign ? ((0ULL - value) & mask) : value;
    return fpu_round_pack(sign, Int<256>(magnitude), 0, is_double, rm);
}
}

CONFIG(CORE_ALU_ADD, 0);
CONFIG(CORE_ALU_SUB, 1);
CONFIG(CORE_ALU_SLL, 2);
CONFIG(CORE_ALU_SLT, 3);
CONFIG(CORE_ALU_SLTU, 4);
CONFIG(CORE_ALU_XOR, 5);
CONFIG(CORE_ALU_SRL, 6);
CONFIG(CORE_ALU_SRA, 7);
CONFIG(CORE_ALU_OR, 8);
CONFIG(CORE_ALU_AND, 9);

CONFIG(CORE_BR_NONE, 0);
CONFIG(CORE_BR_EQ, 1);
CONFIG(CORE_BR_NE, 2);
CONFIG(CORE_BR_LT, 3);
CONFIG(CORE_BR_GE, 4);
CONFIG(CORE_BR_LTU, 5);
CONFIG(CORE_BR_GEU, 6);

CONFIG(CORE_MDU_NONE, 0);
CONFIG(CORE_MDU_MUL, 1);
CONFIG(CORE_MDU_MULH, 2);
CONFIG(CORE_MDU_MULHSU, 3);
CONFIG(CORE_MDU_MULHU, 4);
CONFIG(CORE_MDU_DIV, 5);
CONFIG(CORE_MDU_DIVU, 6);
CONFIG(CORE_MDU_REM, 7);
CONFIG(CORE_MDU_REMU, 8);

CONFIG(CORE_ERR_NONE, 0);
CONFIG(CORE_ERR_ILLEGAL_INSTRUCTION, 1);
CONFIG(CORE_ERR_INSTRUCTION_MISALIGNED, 2);
CONFIG(CORE_ERR_LOAD_MISALIGNED, 3);
CONFIG(CORE_ERR_STORE_MISALIGNED, 4);

CONFIG(CORE_BTB_ENTRIES, 64);
CONFIG(CORE_BTB_INDEX_MASK, 63);

STRUCT(BranchPrediction) {
    uint64_t next_pc;
    bool hit;
    bool taken;
};

STRUCT(BranchUpdate) {
    uint64_t pc;
    uint64_t target;
    uint64_t actual_next_pc;
    uint64_t predicted_next_pc;
    bool predicted_hit;
    bool conditional;
    bool taken;
};

STRUCT(BranchPredictorStats) {
    uint64_t prediction_count;
    uint64_t misprediction_count;
    uint64_t btb_hit_count;
};

STRUCT(CoreDecodedInst) {
    bool legal;
    bool writes_rd;
    bool writes_frd;
    bool use_rs1;
    bool use_rs2;
    bool use_frs1;
    bool use_frs2;
    bool use_frs3;
    bool use_imm;
    bool word_op;
    bool is_lui;
    bool is_auipc;
    bool is_jal;
    bool is_jalr;
    bool is_branch;
    bool is_load;
    bool is_store;
    bool is_fence;
    bool is_muldiv;
    bool is_fpu;
    bool is_float_mem;
    bool is_fp_csr;
    uint8_t rd;
    uint8_t rs1;
    uint8_t rs2;
    uint8_t frs3;
    uint8_t alu_op;
    uint8_t branch_op;
    uint8_t mem_width;
    bool mem_unsigned;
    uint8_t muldiv_op;
    uint32_t inst;
    uint64_t imm;
};

STRUCT(CoreIfIdStage) {
    bool valid;
    uint64_t pc;
    uint64_t predicted_next_pc;
    bool prediction_hit;
    uint32_t inst;
};

STRUCT(CoreIdExStage) {
    bool valid;
    uint64_t pc;
    uint64_t predicted_next_pc;
    bool prediction_hit;
    uint64_t rs1_value;
    uint64_t rs2_value;
    uint64_t frs1_value;
    uint64_t frs2_value;
    uint64_t frs3_value;
    CoreDecodedInst dec;
};

STRUCT(CoreExMemStage) {
    bool valid;
    uint64_t pc;
    uint32_t inst;
    bool writes_rd;
    bool writes_frd;
    uint8_t rd;
    uint64_t result;
    bool is_load;
    bool is_store;
    bool is_float_mem;
    uint8_t mem_width;
    bool mem_unsigned;
    uint64_t mem_addr;
    uint64_t store_data;
    uint8_t fflags;
    bool writes_fflags;
    uint8_t new_fflags;
    bool writes_frm;
    uint8_t new_frm;
    bool error;
    uint8_t error_code;
    uint64_t error_value;
};

STRUCT(CoreMemWbStage) {
    bool valid;
    uint64_t pc;
    uint32_t inst;
    bool writes_rd;
    bool writes_frd;
    uint8_t rd;
    uint64_t wb_data;
    uint8_t fflags;
    bool writes_fflags;
    uint8_t new_fflags;
    bool writes_frm;
    uint8_t new_frm;
    bool error;
    uint8_t error_code;
    uint64_t error_value;
};

STRUCT(CoreStatus) {
    uint64_t cycle_count;
    uint64_t instret_count;
    uint64_t next_fetch_pc;
    bool if_id_valid;
    bool id_ex_valid;
    bool ex_mem_valid;
    bool mem_wb_valid;
    bool muldiv_busy;
    uint32_t muldiv_remaining;
    bool fpu_busy;
    uint8_t fflags;
    uint8_t frm;
    bool error_pending;
    uint8_t error_code;
    uint64_t error_pc;
    uint32_t error_inst;
    uint64_t error_value;
};

STRUCT(CoreMduStatus) {
    bool busy;
    uint32_t remaining;
};

ALIAS(CoreRegisterFile, uint64_t, dims=[32]);
ALIAS(CoreFloatRegisterFile, uint64_t, dims=[32]);
