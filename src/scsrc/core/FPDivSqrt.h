// Synthesizable SystemC mirror of svsrc/core/FPDivSqrt.sv.
//
// Finite, non-zero floating-point significand divider/square-rooter. The
// caller handles IEEE special cases and rounding. This unit intentionally
// retains the reference implementation's fixed 64 iteration response
// latency: one radix-2 step per clock, never a combinational pre-computation.
#ifndef SCSRC_CORE_FPDIVSQRT_H
#define SCSRC_CORE_FPDIVSQRT_H

#include <systemc>

SC_MODULE(FPDivSqrt) {
    using u7   = sc_dt::sc_uint<7>;
    using u64  = sc_dt::sc_uint<64>;
    using u65  = sc_dt::sc_biguint<65>;
    using u128 = sc_dt::sc_biguint<128>;
    using u130 = sc_dt::sc_biguint<130>;
    using u256 = sc_dt::sc_biguint<256>;
    using s32  = sc_dt::sc_int<32>;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_in<bool> req_valid{"req_valid"};
    sc_core::sc_out<bool> req_ready{"req_ready"};
    sc_core::sc_in<bool> req_sqrt{"req_sqrt"};
    sc_core::sc_in<bool> req_sign{"req_sign"};
    sc_core::sc_in<u64> req_significand_a{"req_significand_a"};
    sc_core::sc_in<u64> req_significand_b{"req_significand_b"};
    sc_core::sc_in<s32> req_scale{"req_scale"};
    sc_core::sc_out<bool> resp_valid{"resp_valid"};
    sc_core::sc_in<bool> resp_ready{"resp_ready"};
    sc_core::sc_out<bool> resp_sign{"resp_sign"};
    sc_core::sc_out<u256> resp_magnitude{"resp_magnitude"};
    sc_core::sc_out<s32> resp_scale{"resp_scale"};
    sc_core::sc_out<bool> busy{"busy"};

    SC_CTOR(FPDivSqrt) {
        SC_METHOD(eval);
        sensitive << clk.pos() << req_valid << req_sqrt << req_sign << req_significand_a
                  << req_significand_b << req_scale << resp_ready;
    }

    // `always_ff` at the rising edge, then the two `always_comb` blocks.
    void eval() {
        if (clk.posedge()) seq();
        comb();
    }

    void comb() {
        // One division step: shift-in remainder, restore-and-subtract.
        c_div_remainder_next = u65(div_remainder_q << 1);
        c_div_quotient_next = u128(div_quotient_q << 1);
        if (c_div_remainder_next >= div_divisor_q) {
            c_div_remainder_next = u65(c_div_remainder_next - div_divisor_q);
            c_div_quotient_next[0] = true;
        }

        // One square-root step: two radicand bits per cycle.
        c_sqrt_radicand_next = u128(sqrt_radicand_q << 2);
        c_sqrt_remainder_next = u130(sqrt_remainder_q << 2);
        c_sqrt_remainder_next[1] = bit(sqrt_radicand_q[127]);
        c_sqrt_remainder_next[0] = bit(sqrt_radicand_q[126]);
        c_sqrt_trial = u130((u130(sqrt_root_q) << 2) | u130(1));
        c_sqrt_root_next = u64(sqrt_root_q << 1);
        if (c_sqrt_remainder_next >= c_sqrt_trial) {
            c_sqrt_remainder_next = u130(c_sqrt_remainder_next - c_sqrt_trial);
            c_sqrt_root_next[0] = true;
        }
        c_sqrt_adjusted_scale =
            req_scale.read()[0].to_bool() ? s32(req_scale.read() - 1) : s32(req_scale.read());

        c_req_ready = !st_busy;
        c_resp_valid = st_busy && (iteration_q == u7(64));
        c_resp_sign = sign_q;
        c_resp_scale = st_scale_q;

        c_resp_magnitude = u256(0);
        if (sqrt_q) {
            c_resp_magnitude.range(63, 0) = sqrt_root_q;
            c_resp_magnitude[0] = bit(sqrt_root_q[0]) || sqrt_remainder_q.or_reduce();
        } else {
            c_resp_magnitude.range(127, 0) = div_quotient_q;
            c_resp_magnitude[0] = bit(div_quotient_q[0]) || div_remainder_q.or_reduce();
        }

        req_ready.write(c_req_ready);
        resp_valid.write(c_resp_valid);
        resp_sign.write(c_resp_sign);
        resp_magnitude.write(c_resp_magnitude);
        resp_scale.write(c_resp_scale);
        busy.write(st_busy);
    }

    void seq() {
        if (!rstn.read()) {
            st_busy = false;
            sqrt_q = false;
            sign_q = false;
            st_scale_q = 0;
            iteration_q = u7(0);
            div_divisor_q = u65(0);
            div_remainder_q = u65(0);
            div_quotient_q = u128(0);
            sqrt_radicand_q = u128(0);
            sqrt_remainder_q = u130(0);
            sqrt_root_q = u64(0);
        } else {
            bool n_busy = st_busy;
            bool n_sqrt_q = sqrt_q;
            bool n_sign_q = sign_q;
            s32 n_scale_q = st_scale_q;
            u7 n_iteration_q = iteration_q;
            u65 n_div_divisor_q = div_divisor_q;
            u65 n_div_remainder_q = div_remainder_q;
            u128 n_div_quotient_q = div_quotient_q;
            u128 n_sqrt_radicand_q = sqrt_radicand_q;
            u130 n_sqrt_remainder_q = sqrt_remainder_q;
            u64 n_sqrt_root_q = sqrt_root_q;

            if (c_resp_valid && resp_ready.read()) {
                n_busy = false;
            } else if (st_busy && iteration_q < u7(64)) {
                n_iteration_q = u7(iteration_q + 1);
                if (sqrt_q) {
                    n_sqrt_radicand_q = c_sqrt_radicand_next;
                    n_sqrt_remainder_q = c_sqrt_remainder_next;
                    n_sqrt_root_q = c_sqrt_root_next;
                } else {
                    n_div_remainder_q = c_div_remainder_next;
                    n_div_quotient_q = c_div_quotient_next;
                }
            } else if (req_valid.read() && c_req_ready) {
                n_busy = true;
                n_sqrt_q = req_sqrt.read();
                n_sign_q = req_sign.read();
                n_iteration_q = u7(0);
                if (req_sqrt.read()) {
                    n_sqrt_radicand_q =
                        u128(u128(req_significand_a.read())
                             << (req_scale.read()[0].to_bool() ? 65 : 64));
                    n_sqrt_remainder_q = u130(0);
                    n_sqrt_root_q = u64(0);
                    n_scale_q = s32((c_sqrt_adjusted_scale >> 1) - 32);
                } else {
                    n_div_divisor_q = u65(req_significand_b.read());
                    const u65 a_ext = u65(req_significand_a.read());
                    n_div_remainder_q = (a_ext >= n_div_divisor_q)
                                            ? u65(a_ext - n_div_divisor_q)
                                            : a_ext;
                    n_div_quotient_q = (a_ext >= n_div_divisor_q) ? u128(1) : u128(0);
                    n_scale_q = s32(req_scale.read() - 64);
                }
            }

            st_busy = n_busy;
            sqrt_q = n_sqrt_q;
            sign_q = n_sign_q;
            st_scale_q = n_scale_q;
            iteration_q = n_iteration_q;
            div_divisor_q = n_div_divisor_q;
            div_remainder_q = n_div_remainder_q;
            div_quotient_q = n_div_quotient_q;
            sqrt_radicand_q = n_sqrt_radicand_q;
            sqrt_remainder_q = n_sqrt_remainder_q;
            sqrt_root_q = n_sqrt_root_q;
        }
    }

    template <class T>
    static bool bit(const T& b) {
        return b.to_bool();
    }

    // Registers
    bool st_busy{false};
    bool sqrt_q{false};
    bool sign_q{false};
    s32 st_scale_q{0};
    u7 iteration_q{0};
    u65 div_divisor_q{0};
    u65 div_remainder_q{0};
    u128 div_quotient_q{0};
    u128 sqrt_radicand_q{0};
    u130 sqrt_remainder_q{0};
    u64 sqrt_root_q{0};

    // Combinational nets
    u65 c_div_remainder_next{0};
    u128 c_div_quotient_next{0};
    u128 c_sqrt_radicand_next{0};
    u130 c_sqrt_remainder_next{0};
    u130 c_sqrt_trial{0};
    u64 c_sqrt_root_next{0};
    s32 c_sqrt_adjusted_scale{0};
    bool c_req_ready{true};
    bool c_resp_valid{false};
    bool c_resp_sign{false};
    u256 c_resp_magnitude{0};
    s32 c_resp_scale{0};
};

#endif  // SCSRC_CORE_FPDIVSQRT_H
