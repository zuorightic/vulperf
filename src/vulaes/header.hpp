#pragma once

#include <defhelper.hpp>

// Only elementary GF(2^8) arithmetic remains in the header HELPER domain.
// All higher-level AES combinational blocks (S-box lookups, ShiftRows,
// MixColumns, the on-the-fly key schedule) are flattened directly into the
// modules' TICK_IMPL/SERVICE bodies, so the RTL backend never has to
// recursively inline large helper call trees.
HELPER() {
inline Int<8> aes_mul(Int<8> a, Int<8> b) {
    // Fully expanded xtime chain: equivalent to the usual eight-iteration
    // shift-and-add multiply in GF(2^8) modulo x^8+x^4+x^3+x+1.
    Int<8> product = 0;
    Int<8> a1 = (a << 1) ^ (static_cast<bool>(a.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    Int<8> a2 = (a1 << 1) ^ (static_cast<bool>(a1.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    Int<8> a3 = (a2 << 1) ^ (static_cast<bool>(a2.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    Int<8> a4 = (a3 << 1) ^ (static_cast<bool>(a3.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    Int<8> a5 = (a4 << 1) ^ (static_cast<bool>(a4.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    Int<8> a6 = (a5 << 1) ^ (static_cast<bool>(a5.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    Int<8> a7 = (a6 << 1) ^ (static_cast<bool>(a6.at<7>()) ? Int<8>(0x1b) : Int<8>(0));
    if (static_cast<bool>(b.at<0>())) product = product ^ a;
    if (static_cast<bool>(b.at<1>())) product = product ^ a1;
    if (static_cast<bool>(b.at<2>())) product = product ^ a2;
    if (static_cast<bool>(b.at<3>())) product = product ^ a3;
    if (static_cast<bool>(b.at<4>())) product = product ^ a4;
    if (static_cast<bool>(b.at<5>())) product = product ^ a5;
    if (static_cast<bool>(b.at<6>())) product = product ^ a6;
    if (static_cast<bool>(b.at<7>())) product = product ^ a7;
    return product;
}
}
