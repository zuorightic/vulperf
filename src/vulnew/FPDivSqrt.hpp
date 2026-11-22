#pragma once

#include <defhelper.hpp>

#include "header.hpp"

INTERFACE() {
    SERVICE(s1input, handshake=1,
        ARG(bool) square_root,
        ARG(bool) sign,
        ARG(Int<64>) significand_a,
        ARG(Int<64>) significand_b,
        ARG(int32_t) scale);
    SERVICE(sNoutput, handshake=1,
        RESP(bool) sign,
        RESP(Int<256>) magnitude,
        RESP(int32_t) scale);
}

REGISTER(busy, bool) {
    busy = false;
}
REGISTER(is_square_root, bool) {
    is_square_root = false;
}
REGISTER(result_sign, bool) {
    result_sign = false;
}
REGISTER(result_scale, int32_t) {
    result_scale = 0;
}
REGISTER(iteration, uint8_t) {
    iteration = 0;
}

REGISTER(div_divisor, Int<65>) {
    div_divisor = 0;
}
REGISTER(div_remainder, Int<65>) {
    div_remainder = 0;
}
REGISTER(div_quotient, Int<128>) {
    div_quotient = 0;
}

REGISTER(sqrt_radicand, Int<128>) {
    sqrt_radicand = 0;
}
REGISTER(sqrt_remainder, Int<130>) {
    sqrt_remainder = 0;
}
REGISTER(sqrt_root, Int<64>) {
    sqrt_root = 0;
}

SERVICE(s1input,
    handshake=1,
    ready=!busy,
    ARG(bool) square_root,
    ARG(bool) sign,
    ARG(Int<64>) significand_a,
    ARG(Int<64>) significand_b,
    ARG(int32_t) scale) {
    busy.setnext(true);
    is_square_root.setnext(square_root);
    result_sign.setnext(sign);
    iteration.setnext(0U);

    if (square_root) {
        Int<128> radicand = significand_a;
        int32_t adjusted_scale = scale;
        if ((adjusted_scale & 1) != 0) {
            radicand = radicand << 1U;
            adjusted_scale = adjusted_scale - 1;
        }
        radicand = radicand << 64U;
        sqrt_radicand.setnext(radicand);
        sqrt_remainder.setnext(0);
        sqrt_root.setnext(0);
        result_scale.setnext((adjusted_scale >> 1) - 32);
    } else {
        Int<65> divisor = significand_b;
        Int<65> remainder = significand_a;
        Int<128> quotient = 0;
        if (remainder >= divisor) {
            remainder = remainder - divisor;
            quotient.at<0>() = true;
        }
        div_divisor.setnext(divisor);
        div_remainder.setnext(remainder);
        div_quotient.setnext(quotient);
        result_scale.setnext(scale - 64);
    }
}

TICK_IMPL() {
    if (busy && iteration < 64U) {
        if (is_square_root) {
            Int<128> next_radicand = sqrt_radicand.get() << 2U;
            Int<130> next_remainder = sqrt_remainder.get() << 2U;
            next_remainder.at<1>() = sqrt_radicand.get().at<127>();
            next_remainder.at<0>() = sqrt_radicand.get().at<126>();
            Int<130> trial = (Int<130>(sqrt_root.get()) << 2U) | Int<130>(1);
            Int<64> next_root = sqrt_root.get() << 1U;
            if (next_remainder >= trial) {
                next_remainder = next_remainder - trial;
                next_root.at<0>() = true;
            }
            sqrt_radicand.setnext(next_radicand);
            sqrt_remainder.setnext(next_remainder);
            sqrt_root.setnext(next_root);
        } else {
            Int<65> next_remainder = div_remainder.get() << 1U;
            Int<128> next_quotient = div_quotient.get() << 1U;
            if (next_remainder >= div_divisor.get()) {
                next_remainder = next_remainder - div_divisor.get();
                next_quotient.at<0>() = true;
            }
            div_remainder.setnext(next_remainder);
            div_quotient.setnext(next_quotient);
        }
        iteration.setnext(iteration + 1U);
    }
}

SERVICE(sNoutput,
    handshake=1,
    ready=(busy && iteration == 64U),
    RESP(bool) sign,
    RESP(Int<256>) magnitude,
    RESP(int32_t) scale) {
    sign = result_sign;
    scale = result_scale;
    if (is_square_root) {
        magnitude = Int<256>(sqrt_root.get());
        if (ReduceOr(sqrt_remainder.get())) magnitude.at<0>() = true;
    } else {
        magnitude = Int<256>(div_quotient.get());
        if (ReduceOr(div_remainder.get())) magnitude.at<0>() = true;
    }
    busy.setnext(false);
}
