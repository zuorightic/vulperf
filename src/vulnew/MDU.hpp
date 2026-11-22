#pragma once

#include <defhelper.hpp>

#include "header.hpp"

INTERFACE() {
    SERVICE(s1input, handshake=1,
        ARG(uint8_t) op,
        ARG(bool) word_op,
        ARG(uint64_t) lhs,
        ARG(uint64_t) rhs);
    SERVICE(sNoutput, handshake=1, RESP(uint64_t) result);
}

STRUCT(MduDivDatapath) {
    Int<64> dividend;
    Int<65> divisor;
    Int<65> remainder;
    Int<64> quotient;
};

HELPER() {
enum MduState : uint8_t {
    MDU_IDLE = 0, MDU_PREP, MDU_MUL_TERM, MDU_MUL_SHIFT, MDU_MUL_ACC,
    MDU_MUL_FINISH, MDU_DIV_RUN, MDU_DIV_FINISH, MDU_RESULT, MDU_RESPONSE
};

inline uint64_t mdu_sign_extend_word(uint64_t value) {
    uint64_t low = value & 0xffffffffULL;
    return ((low & 0x80000000ULL) != 0ULL) ? (low | 0xffffffff00000000ULL) : low;
}

inline Int<16> mdu_chunk(Int<64> value, Int<2> index) {
    if (index == 0U) return value.at<15, 0>();
    if (index == 1U) return value.at<31, 16>();
    if (index == 2U) return value.at<47, 32>();
    return value.at<63, 48>();
}

inline MduDivDatapath mdu_divide_step(MduDivDatapath state) {
    Int<65> shifted = state.remainder << 1U;
    shifted.at<0>() = state.dividend.at<63>();
    state.dividend = state.dividend << 1U;
    state.quotient = state.quotient << 1U;
    if (shifted >= state.divisor) {
        shifted = shifted - state.divisor;
        state.quotient.at<0>() = true;
    }
    state.remainder = shifted;
    return state;
}
}

REGISTER(state, uint8_t) { state = MDU_IDLE; }

REGISTER(op_q, uint8_t) { op_q = static_cast<uint8_t>(CORE_MDU_NONE); }
REGISTER(word_q, bool) { word_q = false; }
REGISTER(multiply, bool) { multiply = false; }
REGISTER(negative_q, bool) { negative_q = false; }
REGISTER(dividend_negative_q, bool) { dividend_negative_q = false; }
REGISTER(zero_q, bool) { zero_q = false; }

REGISTER(groups, uint8_t) { groups = 0; }

REGISTER(lhs_q, uint64_t) { lhs_q = 0; }
REGISTER(rhs_q, uint64_t) { rhs_q = 0; }
REGISTER(original, uint64_t) { original = 0; }
REGISTER(lhs_mag, Int<64>) { lhs_mag = 0; }
REGISTER(rhs_mag, Int<64>) { rhs_mag = 0; }

REGISTER(mul_a_index, Int<2>) { mul_a_index = 0; }
REGISTER(mul_b_index, Int<2>) { mul_b_index = 0; }
REGISTER(product, Int<128>) { product = 0; }
REGISTER(mul_term_q, Int<32>) { mul_term_q = 0; }
REGISTER(mul_partial_q, Int<128>) { mul_partial_q = 0; }

REGISTER(div_work, MduDivDatapath) {
    div_work.dividend = 0;
    div_work.divisor = 0;
    div_work.remainder = 0;
    div_work.quotient = 0;
}
REGISTER(selected, uint64_t) { selected = 0; }
REGISTER(sn_result, uint64_t) { sn_result = 0; }

SERVICE(s1input,
    handshake=1,
    ready=(state == MDU_IDLE),
    ARG(uint8_t) op,
    ARG(bool) word_op,
    ARG(uint64_t) lhs,
    ARG(uint64_t) rhs) {
    bool input_multiply = op == CORE_MDU_MUL || op == CORE_MDU_MULH ||
                          op == CORE_MDU_MULHSU || op == CORE_MDU_MULHU;

    lhs_q.setnext(lhs);
    rhs_q.setnext(rhs);
    op_q.setnext(op);
    word_q.setnext(word_op);
    multiply.setnext(input_multiply);
    state.setnext(MDU_PREP);
}

TICK_IMPL() {
    Int<32> timing_mul_term = mdu_chunk(lhs_mag.get(), mul_a_index.get()) *
                              mdu_chunk(rhs_mag.get(), mul_b_index.get());
    uint8_t st = state;
    if (st == MDU_IDLE || st == MDU_RESPONSE) {
        return;
    }

    if (st == MDU_PREP) {
        uint64_t mask = word_q ? 0xffffffffULL : ~0ULL;
        uint64_t lhs_bits = lhs_q.get() & mask;
        uint64_t rhs_bits = rhs_q.get() & mask;
        bool is_mul = multiply;
        bool lhs_signed = is_mul ? (!word_q && (op_q == CORE_MDU_MULH || op_q == CORE_MDU_MULHSU))
                                 : (op_q == CORE_MDU_DIV || op_q == CORE_MDU_REM);
        bool rhs_signed = is_mul ? (!word_q && op_q == CORE_MDU_MULH)
                                 : (op_q == CORE_MDU_DIV || op_q == CORE_MDU_REM);
        uint64_t lhs_sign_bit = word_q ? 0x80000000ULL : 0x8000000000000000ULL;
        bool lhs_neg = lhs_signed && ((lhs_bits & lhs_sign_bit) != 0ULL);
        bool rhs_neg = rhs_signed && ((rhs_bits & lhs_sign_bit) != 0ULL);
        uint64_t lhs_mag_bits = lhs_neg ? ((0ULL - lhs_bits) & mask) : lhs_bits;
        uint64_t rhs_mag_bits = rhs_neg ? ((0ULL - rhs_bits) & mask) : rhs_bits;

        lhs_mag.setnext(lhs_mag_bits);
        rhs_mag.setnext(rhs_mag_bits);
        negative_q.setnext(lhs_neg != rhs_neg);
        original.setnext(lhs_bits);

        if (is_mul) {
            product.setnext(Int<128>(0));
            mul_a_index.setnext(0U);
            mul_b_index.setnext(0U);
            state.setnext(MDU_MUL_TERM);
        } else {
            MduDivDatapath initial;
            initial.dividend = lhs_mag_bits;
            initial.divisor = rhs_mag_bits;
            initial.remainder = Int<65>(0);
            initial.quotient = Int<64>(0);
            div_work.setnext(initial);
            groups.setnext(0U);
            dividend_negative_q.setnext(lhs_neg);
            zero_q.setnext(rhs_bits == 0ULL);
            state.setnext(MDU_DIV_RUN);
        }
    } else if (st == MDU_MUL_TERM) {
        mul_term_q.setnext(timing_mul_term);
        state.setnext(MDU_MUL_SHIFT);
    } else if (st == MDU_MUL_SHIFT) {
        Int<3> shift_words = Int<3>(mul_a_index.get()) + Int<3>(mul_b_index.get());
        mul_partial_q.setnext(Int<128>(mul_term_q.get()) << (shift_words.to<uint32_t>() * 16U));
        state.setnext(MDU_MUL_ACC);
    } else if (st == MDU_MUL_ACC) {
        uint8_t a = mul_a_index.get().to<uint8_t>();
        uint8_t b = mul_b_index.get().to<uint8_t>();
        bool done = a == 3U && b == 3U;
        product.setnext(Int<128>(product.get() + mul_partial_q.get()));
        if (b != 3U) {
            mul_b_index.setnext(static_cast<uint8_t>(b + 1U));
        } else if (!done) {
            mul_b_index.setnext(0U);
            mul_a_index.setnext(static_cast<uint8_t>(a + 1U));
        }
        state.setnext(done ? MDU_MUL_FINISH : MDU_MUL_TERM);
    } else if (st == MDU_MUL_FINISH) {
        Int<128> prod = product.get();
        uint64_t low = Int<64>(prod.at<63, 0>()).to<uint64_t>();
        uint64_t high = Int<64>(prod.at<127, 64>()).to<uint64_t>();
        if (op_q == CORE_MDU_MUL || word_q) {
            selected.setnext(negative_q ? (0ULL - low) : low);
        } else {
            uint64_t borrow = (low != 0ULL) ? 1ULL : 0ULL;
            selected.setnext(negative_q ? ((0ULL - high) - borrow) : high);
        }
        state.setnext(MDU_RESULT);
    } else if (st == MDU_DIV_RUN) {
        div_work.setnext(mdu_divide_step(div_work.get()));
        groups.setnext(static_cast<uint8_t>(groups + 1U));
        if (groups == 63U) {
            state.setnext(MDU_DIV_FINISH);
        }
    } else if (st == MDU_DIV_FINISH) {
        bool want_remainder = op_q == CORE_MDU_REM || op_q == CORE_MDU_REMU;
        uint64_t remainder = Int<64>(div_work.get().remainder.at<63, 0>()).to<uint64_t>();
        uint64_t quotient = Int<64>(div_work.get().quotient).to<uint64_t>();
        uint64_t chosen;
        if (want_remainder) {
            chosen = dividend_negative_q ? (0ULL - remainder) : remainder;
        } else {
            chosen = negative_q ? (0ULL - quotient) : quotient;
        }
        if (zero_q) {
            chosen = want_remainder ? original.get() : ~0ULL;
        }
        selected.setnext(chosen);
        state.setnext(MDU_RESULT);
    } else if (st == MDU_RESULT) {
        uint64_t value = selected.get();
        sn_result.setnext(word_q ? mdu_sign_extend_word(value) : value);
        state.setnext(MDU_RESPONSE);
    }
}

SERVICE(sNoutput,
    handshake=1,
    ready=(state == MDU_RESPONSE),
    RESP(uint64_t) result) {
    result = sn_result;
    state.setnext(MDU_IDLE);
}

QUERY(status, CoreMduStatus) {
    CoreMduStatus value;
    uint8_t st = state;
    value.busy = st != MDU_IDLE;
    uint32_t count;
    if (st == MDU_IDLE) {
        count = 0U;
    } else if (multiply) {
        uint32_t index = (mul_a_index.get().to<uint32_t>() << 2) |
                         mul_b_index.get().to<uint32_t>();
        uint32_t triple = index * 3U;
        if (st == MDU_PREP) count = 52U;
        else if (st == MDU_MUL_TERM) count = 51U - triple;
        else if (st == MDU_MUL_SHIFT) count = 50U - triple;
        else if (st == MDU_MUL_ACC) count = 49U - triple;
        else if (st == MDU_MUL_FINISH) count = 3U;
        else if (st == MDU_RESULT) count = 2U;
        else count = 1U;
    } else {
        if (st == MDU_PREP) count = 67U;
        else if (st == MDU_DIV_RUN) count = 4U + (63U - static_cast<uint32_t>(groups));
        else if (st == MDU_DIV_FINISH) count = 3U;
        else if (st == MDU_RESULT) count = 2U;
        else count = 1U;
    }
    value.remaining = (count > 63U) ? 63U : count;
    return value;
}
