// Synthesizable SystemC mirror of svsrcnew/FPUArithmetic.sv.
//
// Standalone arithmetic pipeline of the RV64FD unit: FADD/FSUB, FMUL and the
// fused FMADD/FMSUB/FNMSUB/FNMADD family.
//
// Interface and latch style follow FPDivSqrt: one in-flight request
// (req_valid/req_ready) and a stored response (resp_valid/resp_ready) that is
// presented in the cycle its producing state is entered and held until it is
// consumed. Ports are plain vectors; the packed operand/intermediate types are
// reconstructed with the same bit layout as the SystemVerilog `struct packed`
// fields. Operand unpacking and the shared normalization, rounding and
// encoding stages stay in the FPU.
#ifndef SCSRC_CORE_FPUARITHMETIC_H
#define SCSRC_CORE_FPUARITHMETIC_H

#include <systemc>

SC_MODULE(FPUArithmetic) {
    using u2   = sc_dt::sc_uint<2>;
    using u3   = sc_dt::sc_uint<3>;
    using u5   = sc_dt::sc_uint<5>;
    using u8   = sc_dt::sc_uint<8>;
    using u9   = sc_dt::sc_uint<9>;
    using u17  = sc_dt::sc_uint<17>;
    using u32  = sc_dt::sc_uint<32>;
    using u33  = sc_dt::sc_biguint<33>;
    using u53  = sc_dt::sc_uint<53>;
    using u54  = sc_dt::sc_biguint<54>;
    using u64  = sc_dt::sc_uint<64>;
    using u65  = sc_dt::sc_biguint<65>;
    using u106 = sc_dt::sc_biguint<106>;
    using u128 = sc_dt::sc_biguint<128>;
    using u129 = sc_dt::sc_biguint<129>;
    using u154 = sc_dt::sc_biguint<154>;
    using u256 = sc_dt::sc_biguint<256>;
    using u359 = sc_dt::sc_biguint<359>;
    using s32  = sc_dt::sc_int<32>;
    using u16_t = sc_dt::sc_uint<16>;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_in<bool> req_valid{"req_valid"};
    sc_core::sc_out<bool> req_ready{"req_ready"};
    sc_core::sc_in<u2> req_class{"req_class"};  // 0=add, 1=subtract, 2=multiply, 3=fused
    sc_core::sc_in<bool> req_neg_product{"req_neg_product"};
    sc_core::sc_in<bool> req_neg_c{"req_neg_c"};
    sc_core::sc_in<bool> req_d{"req_d"};
    sc_core::sc_in<u3> req_rm{"req_rm"};
    sc_core::sc_in<u154> req_a{"req_a"};
    sc_core::sc_in<u154> req_b{"req_b"};
    sc_core::sc_in<u154> req_c{"req_c"};
    sc_core::sc_out<bool> resp_valid{"resp_valid"};
    sc_core::sc_in<bool> resp_ready{"resp_ready"};
    sc_core::sc_out<u359> resp_result{"resp_result"};

    // Same power-on operand the FPU decodes for its own operand registers.
    struct operand_t {
        bool sign{false};
        bool zero{false};
        bool inf{false};
        bool nan{false};
        bool snan{false};
        s32 exponent{0};
        u53 sig{0};
        u64 raw{0};
    };

    SC_CTOR(FPUArithmetic) {
        SC_METHOD(eval);
        sensitive << clk.pos() << req_valid << req_class << req_neg_product << req_neg_c
                  << req_d << req_rm << req_a << req_b << req_c << resp_ready;
    }

    void eval() {
        if (clk.posedge()) seq();
        comb();
    }

    // ---------------------------------------------------------------- comb
    void comb() {
        // Add/subtract: exponent bookkeeping and the negated second operand.
        c_add_b_sign = b_q.sign ^ st_subtract;
        c_add_b_raw = u64(b_q.raw ^ (st_subtract ? (st_d ? u64(0x8000000000000000ull)
                                                          : u64(0x0000000080000000ull))
                                                 : u64(0)));
        c_add_scale_a = s32(s32(a_q.exponent) - (st_d ? 52 : 23));
        c_add_scale_b = s32(s32(b_q.exponent) - (st_d ? 52 : 23));
        c_add_common_scale = (c_add_scale_a >= c_add_scale_b) ? c_add_scale_a : c_add_scale_b;
        c_add_round_scale = s32(c_add_common_scale - 128);

        add_special(c_add_special_q_comb, c_add_special_value_q_comb,
                    c_add_special_flags_q_comb);

        c_add_shift_amt_a = (st_add_align_amt_a >= 0) ? u32(st_add_align_amt_a) : u32(0);
        c_add_shift_amt_b = (st_add_align_amt_b >= 0) ? u32(st_add_align_amt_b) : u32(0);
        c_add_mag_a = right_jam(u256(u256(a_q.sig) << 128), c_add_shift_amt_a);
        c_add_mag_b = right_jam(u256(u256(b_q.sig) << 128), c_add_shift_amt_b);

        // Compare/op-select from the aligned operands, then sign fix-up after
        // the subtract magnitude settles; the 256-bit add/sub runs downstream.
        if (a_q.sign == c_add_b_sign) {
            c_add_sum_sel = u2(0);
        } else if (st_add_mag_a_q >= st_add_mag_b_q) {
            c_add_sum_sel = u2(1);
        } else {
            c_add_sum_sel = u2(2);
        }
        {
            const u128 lo_a = u128(st_add_mag_a_q.range(127, 0));
            const u128 lo_b = u128(st_add_mag_b_q.range(127, 0));
            switch (st_add_sum_sel_q.to_uint()) {
                case 0:
                    c_add_sum_lo = u129(u129(lo_a) + u129(lo_b));
                    break;
                case 1:
                    c_add_sum_lo = u129(u129(lo_a) + u129(flip128(lo_b)) + u129(1));
                    break;
                default:
                    c_add_sum_lo = u129(u129(lo_b) + u129(flip128(lo_a)) + u129(1));
                    break;
            }
        }
        c_add_zero_magnitude = (st_add_sum == u256(0));
        c_add_sum_sign = st_add_sum_sign_q;
        if (c_add_zero_magnitude) {
            c_add_sum_sign = st_add_eq_sign_q ? st_add_sign_a_q
                             : (st_add_sign_a_q == st_add_sign_b_q ? st_add_sign_a_q
                                                                   : (st_rm == u3(2)));
        }

        // Upper segments of the same add/subtract, one shallow group per state.
        {
            const u64 a64 = u64(st_add_mag_a_q.range(191, 128));
            const u64 b64 = u64(st_add_mag_b_q.range(191, 128));
            switch (st_add_sum_sel_q.to_uint()) {
                case 0: c_add_seg64 = u65(u65(a64) + u65(b64) + u65(st_add_sum_carry_q ? 1 : 0)); break;
                case 1: c_add_seg64 = u65(u65(a64) + u65(u64(~b64)) + u65(st_add_sum_carry_q ? 1 : 0)); break;
                default: c_add_seg64 = u65(u65(b64) + u65(u64(~a64)) + u65(st_add_sum_carry_q ? 1 : 0)); break;
            }
            const u32 a32 = u32(st_add_mag_a_q.range(223, 192));
            const u32 b32 = u32(st_add_mag_b_q.range(223, 192));
            const unsigned carry64 = c_add_seg64.bit(64) ? 1u : 0u;
            switch (st_add_sum_sel_q.to_uint()) {
                case 0: c_add_seg32 = u33(u33(a32) + u33(b32) + u33(carry64)); break;
                case 1: c_add_seg32 = u33(u33(a32) + u33(u32(~b32)) + u33(carry64)); break;
                default: c_add_seg32 = u33(u33(b32) + u33(u32(~a32)) + u33(carry64)); break;
            }
        }
        {
            const u16_t a16 = u16_t(st_add_mag_a_q.range(239, 224));
            const u16_t b16 = u16_t(st_add_mag_b_q.range(239, 224));
            const unsigned carry32 = c_add_seg32.bit(32) ? 1u : 0u;
            switch (st_add_sum_sel_q.to_uint()) {
                case 0: c_add_seg16 = u17(u17(a16) + u17(b16) + u17(carry32)); break;
                case 1: c_add_seg16 = u17(u17(a16) + u17(u16_t(~b16)) + u17(carry32)); break;
                default: c_add_seg16 = u17(u17(b16) + u17(u16_t(~a16)) + u17(carry32)); break;
            }
        }
        {
            const u8 a8a = u8(st_add_mag_a_q.range(247, 240));
            const u8 b8a = u8(st_add_mag_b_q.range(247, 240));
            const u8 a8b = u8(st_add_mag_a_q.range(255, 248));
            const u8 b8b = u8(st_add_mag_b_q.range(255, 248));
            const unsigned carry16 = c_add_seg16.bit(16) ? 1u : 0u;
            switch (st_add_sum_sel_q.to_uint()) {
                case 0: c_add_seg8a = u9(u9(a8a) + u9(b8a) + u9(carry16)); break;
                case 1: c_add_seg8a = u9(u9(a8a) + u9(u8(~b8a)) + u9(carry16)); break;
                default: c_add_seg8a = u9(u9(b8a) + u9(u8(~a8a)) + u9(carry16)); break;
            }
            switch (st_add_sum_sel_q.to_uint()) {
                case 0: c_add_seg8b = u9(u9(a8b) + u9(b8b) + u9(carry16)); break;
                case 1: c_add_seg8b = u9(u9(a8b) + u9(u8(~b8b)) + u9(carry16)); break;
                default: c_add_seg8b = u9(u9(b8b) + u9(u8(~a8b)) + u9(carry16)); break;
            }
        }

        // Multiply: sign/scale and the special-class check.
        c_mul_sign = a_q.sign ^ b_q.sign;
        c_mul_scale = s32(s32(a_q.exponent) + s32(b_q.exponent) - (st_d ? 104 : 46));
        c_mul_special_q_comb = true;
        c_mul_special_value_q_comb = canonical_nan(st_d);
        c_mul_special_flags_q_comb = u5(0);
        if (a_q.snan || b_q.snan) c_mul_special_flags_q_comb = u5(0x10);
        else if (a_q.nan || b_q.nan) c_mul_special_flags_q_comb = u5(0);
        else if ((a_q.inf && b_q.zero) || (a_q.zero && b_q.inf))
            c_mul_special_flags_q_comb = u5(0x10);
        else if (a_q.inf || b_q.inf)
            c_mul_special_value_q_comb = infinity(c_mul_sign, st_d);
        else if (a_q.zero || b_q.zero)
            c_mul_special_value_q_comb = signed_zero(c_mul_sign, st_d);
        else c_mul_special_q_comb = false;

        // Fused multiply-add: exponent bookkeeping and special-class checks.
        c_fma_product_sign = a_q.sign ^ b_q.sign ^ st_neg_product;
        c_fma_c_sign = c_q.sign ^ st_neg_c;
        c_fma_product_scale = s32(s32(a_q.exponent) + s32(b_q.exponent) - (st_d ? 104 : 46));
        c_fma_c_scale = s32(s32(c_q.exponent) - (st_d ? 52 : 23));
        c_fma_common_scale = (c_fma_product_scale >= c_fma_c_scale) ? c_fma_product_scale
                                                                    : c_fma_c_scale;
        c_fma_round_scale = s32(c_fma_common_scale - 128);
        fma_special(c_fma_special_q_comb, c_fma_special_value_q_comb, c_fma_special_flags_q_comb);

        // Blocked 53x53 multiply: one 16x16 chunk product per MUL_TERM state.
        c_mul_term = u32(u64(sig_chunk(a_q.sig, st_mul_a_index)) *
                         u64(sig_chunk(b_q.sig, st_mul_b_index)));
        c_mul_shift = u32(16u * st_mul_a_index.to_uint() + 16u * st_mul_b_index.to_uint());
        c_mul_term_shifted = u128(u128(st_mul_term_q) << c_mul_shift.to_uint());
        c_mul_term_shifted_lo = u53(c_mul_term_shifted.range(52, 0));
        c_mul_term_shifted_hi = u53(c_mul_term_shifted.range(105, 53));
        // True carry out of the low 53-bit accumulation half; the upper half
        // adds it on the following step.
        c_mul_low_sum = u54(u54(u54(st_mul_accum.range(52, 0)) +
                                u54(c_mul_term_shifted_lo)));

        // FMA alignment and op-select; the 256-bit add/sub runs downstream.
        c_fma_shift_amt_p = (st_fma_align_amt_p >= 0) ? u32(st_fma_align_amt_p) : u32(0);
        c_fma_shift_amt_c = (st_fma_align_amt_c >= 0) ? u32(st_fma_align_amt_c) : u32(0);
        c_fma_product_aligned = right_jam(u256(u256(st_fma_product_value) << 128),
                                          c_fma_shift_amt_p);
        c_fma_c_aligned = right_jam(u256(u256(c_q.sig) << 128), c_fma_shift_amt_c);

        if (st_fma_product_sign_q == st_fma_c_sign_q) {
            c_fma_sum_take_sub = false;
        } else if (st_fma_product_mag >= st_fma_c_mag) {
            c_fma_sum_take_sub = true;
        } else {
            c_fma_sum_take_sub = true;
        }
        c_fma_sum_sign = (st_fma_sum_sel_q == u2(2)) ? st_fma_c_sign_q : st_fma_product_sign_q;
        if (st_fma_sum_q_eq_zero) {
            c_fma_sum_sign = (st_fma_product_sign_q == st_fma_c_sign_q)
                                 ? st_fma_product_sign_q
                                 : (st_rm == u3(2));
        }

        // Upper FMA sum segments, carrying into the next one exactly like the
        // add/subtract path above.
        {
            const u128 p_lo = u128(st_fma_product_mag.range(127, 0));
            const u128 c_lo = u128(st_fma_c_mag.range(127, 0));
            switch (st_fma_sum_sel_q.to_uint()) {
                case 0: c_fma_sum_lo = u129(u129(p_lo) + u129(c_lo)); break;
                case 1: c_fma_sum_lo = u129(u129(p_lo) + u129(flip128(c_lo)) + u129(1)); break;
                default: c_fma_sum_lo = u129(u129(c_lo) + u129(flip128(p_lo)) + u129(1)); break;
            }
            const u64 p64 = u64(st_fma_product_mag.range(191, 128));
            const u64 c64 = u64(st_fma_c_mag.range(191, 128));
            switch (st_fma_sum_sel_q.to_uint()) {
                case 0: c_fma_seg64 = u65(u65(p64) + u65(c64) + u65(st_fma_sum_carry_q ? 1 : 0)); break;
                case 1: c_fma_seg64 = u65(u65(p64) + u65(u64(~c64)) + u65(st_fma_sum_carry_q ? 1 : 0)); break;
                default: c_fma_seg64 = u65(u65(c64) + u65(u64(~p64)) + u65(st_fma_sum_carry_q ? 1 : 0)); break;
            }
            const u32 p32 = u32(st_fma_product_mag.range(223, 192));
            const u32 c32 = u32(st_fma_c_mag.range(223, 192));
            const unsigned carry64 = c_fma_seg64.bit(64) ? 1u : 0u;
            switch (st_fma_sum_sel_q.to_uint()) {
                case 0: c_fma_seg32 = u33(u33(p32) + u33(c32) + u33(carry64)); break;
                case 1: c_fma_seg32 = u33(u33(p32) + u33(u32(~c32)) + u33(carry64)); break;
                default: c_fma_seg32 = u33(u33(c32) + u33(u32(~p32)) + u33(carry64)); break;
            }
            const u16_t p16 = u16_t(st_fma_product_mag.range(239, 224));
            const u16_t c16 = u16_t(st_fma_c_mag.range(239, 224));
            const unsigned carry32 = c_fma_seg32.bit(32) ? 1u : 0u;
            switch (st_fma_sum_sel_q.to_uint()) {
                case 0: c_fma_seg16 = u17(u17(p16) + u17(c16) + u17(carry32)); break;
                case 1: c_fma_seg16 = u17(u17(p16) + u17(u16_t(~c16)) + u17(carry32)); break;
                default: c_fma_seg16 = u17(u17(c16) + u17(u16_t(~p16)) + u17(carry32)); break;
            }
            const u8 p8a = u8(st_fma_product_mag.range(247, 240));
            const u8 c8a = u8(st_fma_c_mag.range(247, 240));
            const u8 p8b = u8(st_fma_product_mag.range(255, 248));
            const u8 c8b = u8(st_fma_c_mag.range(255, 248));
            const unsigned carry16b = c_fma_seg16.bit(16) ? 1u : 0u;
            switch (st_fma_sum_sel_q.to_uint()) {
                case 0: c_fma_seg8a = u9(u9(p8a) + u9(c8a) + u9(carry16b)); break;
                case 1: c_fma_seg8a = u9(u9(p8a) + u9(u8(~c8a)) + u9(carry16b)); break;
                default: c_fma_seg8a = u9(u9(c8a) + u9(u8(~p8a)) + u9(carry16b)); break;
            }
            switch (st_fma_sum_sel_q.to_uint()) {
                case 0: c_fma_seg8b = u9(u9(p8b) + u9(c8b) + u9(carry16b)); break;
                case 1: c_fma_seg8b = u9(u9(p8b) + u9(u8(~c8b)) + u9(carry16b)); break;
                default: c_fma_seg8b = u9(u9(c8b) + u9(u8(~p8b)) + u9(carry16b)); break;
            }
        }

        // Interface outputs.
        c_req_ready = (st_state == IDLE);
        c_resp_valid = (st_state == ADD_SUM5) ||
                       (st_state == MUL_DONE && !st_mul_fma) ||
                       (st_state == FMA_SUM5) ||
                       (st_state == ADD_PREP && c_add_special_q_comb) ||
                       (st_state == MUL_PRODUCT && c_mul_special_q_comb) ||
                       (st_state == FMA_PRODUCT && c_fma_special_q_comb);
        // The result is assembled from the pipeline registers in the cycle the
        // producing state is entered, which keeps the FPU's latency unchanged.
        c_resp_result = u359(0);
        if (st_state == ADD_SUM5) {
            c_resp_result = pack_intermediate(false, u64(0), u5(0), c_add_sum_sign,
                                              st_add_sum, c_add_round_scale);
        } else if (st_state == MUL_DONE) {
            // {150'd0, mul_accum} in the reference places the product in the
            // low 106 bits of the magnitude field.
            c_resp_result = pack_intermediate(false, u64(0), u5(0), c_mul_sign,
                                              u256(st_mul_accum), c_mul_scale);
        } else if (st_state == FMA_SUM5) {
            c_resp_result = pack_intermediate(false, u64(0), u5(0), c_fma_sum_sign,
                                              st_fma_sum, st_fma_round_scale_q);
        } else if (st_state == ADD_PREP) {
            c_resp_result = pack_intermediate(true, c_add_special_value_q_comb,
                                              c_add_special_flags_q_comb, false,
                                              u256(0), s32(0));
        } else if (st_state == MUL_PRODUCT) {
            c_resp_result = pack_intermediate(c_mul_special_q_comb,
                                              c_mul_special_value_q_comb,
                                              c_mul_special_flags_q_comb, c_mul_sign,
                                              u256(0), c_mul_scale);
        } else if (st_state == FMA_PRODUCT) {
            c_resp_result = pack_intermediate(true, c_fma_special_value_q_comb,
                                              c_fma_special_flags_q_comb, false,
                                              u256(0), s32(0));
        }

        req_ready.write(c_req_ready);
        resp_valid.write(c_resp_valid);
        resp_result.write(c_resp_result);
    }

    // ---------------------------------------------------------------- seq
    void seq() {
        if (!rstn.read()) {
            st_state = IDLE;
            a_q = empty_operand();
            b_q = empty_operand();
            c_q = empty_operand();
            st_class = u2(0);
            st_d = false;
            st_rm = u3(0);
            st_neg_product = false;
            st_neg_c = false;
            st_subtract = false;
            st_add_mag_a_q = u256(0);
            st_add_mag_b_q = u256(0);
            st_mul_accum = u106(0);
            st_mul_a_index = u2(0);
            st_mul_b_index = u2(0);
            st_mul_fma = false;
            st_mul_term_q = u32(0);
            st_mul_term_shifted_q = u106(0);
            st_mul_term_hi_q = u53(0);
            st_fma_product_value = u106(0);
            st_fma_product_mag = u256(0);
            st_fma_c_mag = u256(0);
        } else {
            switch (st_state) {
                case IDLE:
                    if (req_valid.read()) {
                        a_q = unpack_operand(req_a.read());
                        b_q = unpack_operand(req_b.read());
                        c_q = unpack_operand(req_c.read());
                        st_class = req_class.read();
                        st_d = req_d.read();
                        st_rm = req_rm.read();
                        st_neg_product = req_neg_product.read();
                        st_neg_c = req_neg_c.read();
                        st_subtract = (req_class.read() == u2(1));
                        if (req_class.read() == u2(2)) st_state = MUL_PRODUCT;
                        else if (req_class.read() == u2(3)) st_state = FMA_PRODUCT;
                        else st_state = ADD_PREP;
                    }
                    break;
                case ADD_PREP:
                    if (c_add_special_q_comb) {
                        // Response is presented combinationally this cycle.
                        if (resp_ready.read()) st_state = IDLE;
                    } else {
                        st_add_scale_a_q = c_add_scale_a;
                        st_add_scale_b_q = c_add_scale_b;
                        st_state = ADD_SCALE;
                    }
                    break;
                case ADD_SCALE:
                    st_add_common_scale_q = c_add_common_scale;
                    st_state = ADD_ALIGN;
                    break;
                case ADD_ALIGN:
                    st_add_align_amt_a = s32(st_add_common_scale_q - st_add_scale_a_q);
                    st_add_align_amt_b = s32(st_add_common_scale_q - st_add_scale_b_q);
                    st_state = ADD_SHIFT;
                    break;
                case ADD_SHIFT:
                    st_add_mag_a_q = c_add_mag_a;
                    st_add_mag_b_q = c_add_mag_b;
                    st_state = ADD_CMP;
                    break;
                case ADD_CMP:
                    st_add_eq_sign_q = (a_q.sign == c_add_b_sign);
                    st_add_sign_a_q = a_q.sign;
                    st_add_sign_b_q = c_add_b_sign;
                    st_add_sum_sel_q = c_add_sum_sel;
                    if (c_add_sum_sel == u2(0)) st_add_sum_sign_q = a_q.sign;
                    else if (c_add_sum_sel == u2(1)) st_add_sum_sign_q = a_q.sign;
                    else st_add_sum_sign_q = c_add_b_sign;
                    st_state = ADD_SUM0;
                    break;
                case ADD_SUM0: {
                    const u129 lo = c_add_sum_lo;
                    st_add_sum_carry_q = lo.bit(128);
                    st_add_sum.range(127, 0) = u128(lo.range(127, 0));
                    st_state = ADD_SUM1;
                    break;
                }
                case ADD_SUM1:
                    st_add_sum.range(191, 128) = u64(c_add_seg64.range(63, 0));
                    st_add_sum.range(223, 192) = u32(c_add_seg32.range(31, 0));
                    st_add_sum_carry_q = c_add_seg32.bit(32);
                    st_state = ADD_SUM2;
                    break;
                case ADD_SUM2:
                    st_add_sum.range(239, 224) = u16_t(c_add_seg16.range(15, 0));
                    st_add_sum_carry_q = c_add_seg16.bit(16);
                    st_state = ADD_SUM3;
                    break;
                case ADD_SUM3:
                    st_add_sum.range(247, 240) = u8(c_add_seg8a.range(7, 0));
                    st_add_sum_carry_q = c_add_seg8a.bit(8);
                    st_state = ADD_SUM4;
                    break;
                case ADD_SUM4:
                    // The carry out of bit 255 is dropped, as in the reference.
                    st_add_sum.range(255, 248) = u8(c_add_seg8b.range(7, 0));
                    st_state = ADD_SUM5;
                    break;
                case ADD_SUM5:
                    if (resp_ready.read()) st_state = IDLE;
                    break;
                case MUL_PRODUCT:
                    st_mul_fma = false;
                    st_mul_accum = u106(0);
                    st_mul_a_index = u2(0);
                    st_mul_b_index = u2(0);
                    if (c_mul_special_q_comb) {
                        if (resp_ready.read()) st_state = IDLE;
                    } else {
                        st_state = MUL_TERM;
                    }
                    break;
                case MUL_TERM:
                    st_mul_term_q = c_mul_term;
                    st_state = MUL_SHIFT;
                    break;
                case MUL_SHIFT:
                    st_mul_term_shifted_q = u106(c_mul_term_shifted.range(105, 0));
                    st_mul_term_hi_q = c_mul_term_shifted_hi;
                    st_state = MUL_ACC_LO;
                    break;
                case MUL_ACC_LO:
                    st_mul_accum.range(52, 0) = u53(c_mul_low_sum.range(52, 0));
                    st_mul_carry_q = c_mul_low_sum.bit(53);
                    st_state = MUL_ACC_HI;
                    break;
                case MUL_ACC_HI:
                    if (st_mul_carry_q)
                        st_mul_accum.range(105, 53) =
                            u53(u53(st_mul_accum.range(105, 53)) + u53(st_mul_term_hi_q) + u53(1));
                    else
                        st_mul_accum.range(105, 53) =
                            u53(u53(st_mul_accum.range(105, 53)) + u53(st_mul_term_hi_q));
                    if (st_mul_a_index == u2(3) && st_mul_b_index == u2(3)) {
                        st_state = MUL_DONE;
                    } else if (st_mul_b_index != u2(3)) {
                        st_state = MUL_TERM;
                        st_mul_b_index = u2(st_mul_b_index + 1);
                    } else {
                        st_state = MUL_TERM;
                        st_mul_b_index = u2(0);
                        st_mul_a_index = u2(st_mul_a_index + 1);
                    }
                    break;
                case MUL_DONE:
                    if (st_mul_fma) {
                        st_fma_product_value = st_mul_accum;
                        st_state = FMA_SPECIAL;
                    } else if (resp_ready.read()) {
                        st_state = IDLE;
                    }
                    break;
                case FMA_PRODUCT:
                    st_mul_fma = true;
                    st_mul_accum = u106(0);
                    st_mul_a_index = u2(0);
                    st_mul_b_index = u2(0);
                    if (c_fma_special_q_comb) {
                        if (resp_ready.read()) st_state = IDLE;
                    } else {
                        st_state = MUL_TERM;
                    }
                    break;
                // The product register value is only consumed from FMA_SPECIAL
                // onward, so the class check never chains into exponent math.
                case FMA_SPECIAL:
                    st_fma_product_scale_q = c_fma_product_scale;
                    st_fma_c_scale_q = c_fma_c_scale;
                    st_fma_product_sign_q = c_fma_product_sign;
                    st_fma_c_sign_q = c_fma_c_sign;
                    st_fma_round_scale_q = c_fma_round_scale;
                    st_state = FMA_SCALE0;
                    break;
                case FMA_SCALE0:
                    st_fma_common_scale_q = c_fma_common_scale;
                    st_state = FMA_SCALE1;
                    break;
                case FMA_SCALE1:
                    st_fma_align_amt_p = s32(st_fma_common_scale_q - st_fma_product_scale_q);
                    st_fma_align_amt_c = s32(st_fma_common_scale_q - st_fma_c_scale_q);
                    st_state = FMA_ALIGN_P;
                    break;
                case FMA_ALIGN_P:
                    st_fma_product_mag = c_fma_product_aligned;
                    st_state = FMA_ALIGN_C;
                    break;
                case FMA_ALIGN_C:
                    st_fma_c_mag = c_fma_c_aligned;
                    st_state = FMA_CMP;
                    break;
                case FMA_CMP:
                    if (st_fma_product_sign_q == st_fma_c_sign_q) st_fma_sum_sel_q = u2(0);
                    else if (st_fma_product_mag >= st_fma_c_mag) st_fma_sum_sel_q = u2(1);
                    else st_fma_sum_sel_q = u2(2);
                    st_state = FMA_SUM0;
                    break;
                case FMA_SUM0: {
                    const u129 lo = c_fma_sum_lo;
                    st_fma_sum_carry_q = lo.bit(128);
                    st_fma_sum.range(127, 0) = u128(lo.range(127, 0));
                    st_fma_sum_q_eq_zero = (st_fma_product_mag == st_fma_c_mag);
                    st_state = FMA_SUM1;
                    break;
                }
                case FMA_SUM1:
                    st_fma_sum.range(191, 128) = u64(c_fma_seg64.range(63, 0));
                    st_fma_sum.range(223, 192) = u32(c_fma_seg32.range(31, 0));
                    st_fma_sum_carry_q = c_fma_seg32.bit(32);
                    st_state = FMA_SUM2;
                    break;
                case FMA_SUM2:
                    st_fma_sum.range(239, 224) = u16_t(c_fma_seg16.range(15, 0));
                    st_fma_sum_carry_q = c_fma_seg16.bit(16);
                    st_state = FMA_SUM3;
                    break;
                case FMA_SUM3:
                    st_fma_sum.range(247, 240) = u8(c_fma_seg8a.range(7, 0));
                    st_fma_sum_carry_q = c_fma_seg8a.bit(8);
                    st_state = FMA_SUM4;
                    break;
                case FMA_SUM4:
                    // The carry out of bit 255 is dropped, as in the reference.
                    st_fma_sum.range(255, 248) = u8(c_fma_seg8b.range(7, 0));
                    st_state = FMA_SUM5;
                    break;
                case FMA_SUM5:
                    if (resp_ready.read()) st_state = IDLE;
                    break;
                default:
                    st_state = IDLE;
                    break;
            }
        }
    }

    // ----------------------------------------------------------- constants
    // State encoding matches the pipeline states of the monolithic FPU.
    enum state_t {
        IDLE = 0,
        ADD_PREP = 2, ADD_SCALE = 3, ADD_ALIGN = 4, ADD_SHIFT = 5, ADD_CMP = 6,
        ADD_SUM0 = 7, ADD_SUM1 = 8, ADD_SUM2 = 9, ADD_SUM3 = 10,
        ADD_SUM4 = 11, ADD_SUM5 = 12,
        MUL_PRODUCT = 13, MUL_TERM = 14, MUL_SHIFT = 15, MUL_ACC_LO = 16,
        MUL_ACC_HI = 17, MUL_DONE = 18,
        FMA_PRODUCT = 19, FMA_SPECIAL = 20, FMA_SCALE0 = 21, FMA_SCALE1 = 22,
        FMA_ALIGN_P = 23, FMA_ALIGN_C = 24, FMA_CMP = 25,
        FMA_SUM0 = 26, FMA_SUM1 = 27, FMA_SUM2 = 28, FMA_SUM3 = 29,
        FMA_SUM4 = 30, FMA_SUM5 = 31
    };

    // ------------------------------------------------------------- helpers
    static operand_t empty_operand() {
        operand_t u;
        u.zero = true;
        u.exponent = s32(-1022);
        return u;
    }

    static u64 canonical_nan(bool d) {
        return d ? u64(0x7ff8000000000000ull) : u64(0xffffffff7fc00000ull);
    }

    static u64 infinity(bool s, bool d) {
        return d ? u64((u64(s ? 1 : 0) << 63) | u64(0x7ff0000000000000ull))
                 : u64(0xffffffff00000000ull | (u64(s ? 1 : 0) << 31) | u64(0x7f800000ull));
    }

    static u64 signed_zero(bool s, bool d) {
        return d ? u64(u64(s ? 1 : 0) << 63)
                 : u64(0xffffffff00000000ull | (u64(s ? 1 : 0) << 31));
    }

    // sc_biguint has no bitwise NOT; ~v for 128-bit operands is computed as
    // two's-complement minus one, which wraps to the flipped pattern.
    static u128 flip128(const u128& v) { return u128(u128(u128(0) - v) - u128(1)); }

    // Width-clipped right shift with sticky bit jammed into bit 0.
    static u256 right_jam(const u256& x, const u32& amount) {
        u256 y{0};
        bool sticky = false;
        const int amt = static_cast<int>(amount.to_uint64());
        if (amt >= 256) {
            y = u256(0);
            sticky = x.or_reduce();
        } else {
            y = u256(x >> amt);
            if (amt > 0) {
                const u256 t = u256(x << (256 - amt));
                sticky = t.or_reduce();
            }
        }
        if (amt == 0) sticky = false;
        if (sticky) y[0] = true;
        return y;
    }

    static u53 sig_chunk(const u53& value, const u2& index) {
        switch (index.to_uint()) {
            case 0: return u53(value.range(15, 0));
            case 1: return u53(value.range(31, 16));
            case 2: return u53(value.range(47, 32));
            default: return u53(u53(value.range(52, 48)));  // {11'd0, value[52:48]}
        }
    }

    // operand_t <-> req vector packing, matching the SystemVerilog struct.
    static u154 pack_operand(const operand_t& v) {
        u154 r{0};
        r[153] = v.sign;
        r[152] = v.zero;
        r[151] = v.inf;
        r[150] = v.nan;
        r[149] = v.snan;
        r.range(148, 117) = u32(sc_dt::sc_uint<32>(v.exponent.to_uint()));
        r.range(116, 64) = v.sig;
        r.range(63, 0) = v.raw;
        return r;
    }

    static operand_t unpack_operand(const u154& r) {
        operand_t v;
        v.sign = r.bit(153);
        v.zero = r.bit(152);
        v.inf = r.bit(151);
        v.nan = r.bit(150);
        v.snan = r.bit(149);
        v.exponent = s32(sc_dt::sc_uint<32>(r.range(148, 117).to_uint64()));
        v.sig = u53(r.range(116, 64));
        v.raw = u64(r.range(63, 0));
        return v;
    }

    static u359 pack_intermediate(bool direct, const u64& value, const u5& flags, bool sign,
                                  const u256& magnitude, const s32& scale) {
        u359 r{0};
        r[358] = direct;
        r.range(357, 294) = value;
        r.range(293, 289) = flags;
        r[288] = sign;
        r.range(287, 32) = magnitude;
        r.range(31, 0) = u32(sc_dt::sc_uint<32>(scale.to_uint()));
        return r;
    }

    // Special-class checks for add/subtract (mirrors add_calc's priority).
    void add_special(bool& special, u64& value, u5& flags) const {
        special = false;
        value = u64(0);
        flags = u5(0);
        if (a_q.nan || b_q.nan) {
            value = st_d ? u64(0x7ff8000000000000ull) : u64(0xffffffff7fc00000ull);
            flags = u5((a_q.snan || b_q.snan) ? 0x10 : 0);
            special = true;
        } else if (a_q.inf && b_q.inf && a_q.sign != c_add_b_sign) {
            value = st_d ? u64(0x7ff8000000000000ull) : u64(0xffffffff7fc00000ull);
            flags = u5(0x10);
            special = true;
        } else if (a_q.inf) {
            value = infinity(a_q.sign, st_d);
            special = true;
        } else if (b_q.inf) {
            value = infinity(c_add_b_sign, st_d);
            special = true;
        } else if (a_q.zero && b_q.zero) {
            value = signed_zero((a_q.sign == c_add_b_sign) ? a_q.sign : (st_rm == u3(2)), st_d);
            special = true;
        } else if (a_q.zero) {
            value = st_d ? c_add_b_raw : u64(0xffffffff00000000ull | c_add_b_raw.range(31, 0));
            special = true;
        } else if (b_q.zero) {
            value = st_d ? a_q.raw : u64(0xffffffff00000000ull | a_q.raw.range(31, 0));
            special = true;
        }
    }

    // Special-class checks for the fused family (mirrors fma_calc's priority).
    void fma_special(bool& special, u64& value, u5& flags) const {
        special = true;
        value = canonical_nan(st_d);
        flags = u5(0);
        if (a_q.snan || b_q.snan || c_q.snan ||
            ((a_q.inf && b_q.zero) || (a_q.zero && b_q.inf)))
            flags = u5(0x10);
        else if (a_q.nan || b_q.nan || c_q.nan) flags = u5(0);
        else if ((a_q.inf || b_q.inf) && c_q.inf && c_fma_product_sign != c_fma_c_sign)
            flags = u5(0x10);
        else if (a_q.inf || b_q.inf)
            value = infinity(c_fma_product_sign, st_d);
        else if (c_q.inf)
            value = infinity(c_fma_c_sign, st_d);
        else special = false;
    }

    // -------------------------------------------------------------- state
    int st_state{IDLE};
    operand_t a_q{}, b_q{}, c_q{};
    u2 st_class{0};
    bool st_d{false};
    u3 st_rm{0};
    bool st_neg_product{false}, st_neg_c{false}, st_subtract{false};

    bool st_add_scale_a_q_stored{false};  // placeholder to keep grouping clear
    s32 st_add_scale_a_q{0}, st_add_scale_b_q{0}, st_add_common_scale_q{0};
    s32 st_add_align_amt_a{0}, st_add_align_amt_b{0};
    u256 st_add_mag_a_q{0}, st_add_mag_b_q{0};
    u2 st_add_sum_sel_q{0};
    bool st_add_sum_carry_q{false};
    u256 st_add_sum{0};
    bool st_add_sum_sign_q{false}, st_add_eq_sign_q{false};
    bool st_add_sign_a_q{false}, st_add_sign_b_q{false};

    u106 st_mul_accum{0};
    bool st_mul_carry_q{false};
    u32 st_mul_term_q{0};
    u106 st_mul_term_shifted_q{0};
    u53 st_mul_term_hi_q{0};
    u2 st_mul_a_index{0}, st_mul_b_index{0};
    bool st_mul_fma{false};

    u106 st_fma_product_value{0};
    s32 st_fma_product_scale_q{0}, st_fma_c_scale_q{0};
    s32 st_fma_common_scale_q{0}, st_fma_round_scale_q{0};
    s32 st_fma_align_amt_p{0}, st_fma_align_amt_c{0};
    bool st_fma_product_sign_q{false}, st_fma_c_sign_q{false};
    u256 st_fma_product_mag{0}, st_fma_c_mag{0};
    u2 st_fma_sum_sel_q{0};
    bool st_fma_sum_carry_q{false};
    u256 st_fma_sum{0};
    bool st_fma_sum_q_eq_zero{false};

    // -------------------------------------------------- combinational nets
    bool c_add_b_sign{false};
    u64 c_add_b_raw{0};
    s32 c_add_scale_a{0}, c_add_scale_b{0}, c_add_common_scale{0}, c_add_round_scale{0};
    bool c_add_special_q_comb{false};
    u64 c_add_special_value_q_comb{0};
    u5 c_add_special_flags_q_comb{0};
    u32 c_add_shift_amt_a{0}, c_add_shift_amt_b{0};
    u256 c_add_mag_a{0}, c_add_mag_b{0};
    u2 c_add_sum_sel{0};
    u129 c_add_sum_lo{0};
    u65 c_add_seg64{0};
    u33 c_add_seg32{0};
    u17 c_add_seg16{0};
    u9 c_add_seg8a{0}, c_add_seg8b{0};
    bool c_add_sum_sign{false};
    bool c_add_zero_magnitude{false};

    bool c_mul_sign{false};
    s32 c_mul_scale{0};
    bool c_mul_special_q_comb{false};
    u64 c_mul_special_value_q_comb{0};
    u5 c_mul_special_flags_q_comb{0};
    u32 c_mul_term{0};
    u32 c_mul_shift{0};
    u128 c_mul_term_shifted{0};
    u53 c_mul_term_shifted_lo{0}, c_mul_term_shifted_hi{0};
    u54 c_mul_low_sum{0};

    bool c_fma_product_sign{false}, c_fma_c_sign{false};
    s32 c_fma_product_scale{0}, c_fma_c_scale{0}, c_fma_common_scale{0}, c_fma_round_scale{0};
    bool c_fma_special_q_comb{false};
    u64 c_fma_special_value_q_comb{0};
    u5 c_fma_special_flags_q_comb{0};
    u32 c_fma_shift_amt_p{0}, c_fma_shift_amt_c{0};
    u256 c_fma_product_aligned{0}, c_fma_c_aligned{0};
    bool c_fma_sum_take_sub{false};
    bool c_fma_sum_sign{false};
    u129 c_fma_sum_lo{0};
    u65 c_fma_seg64{0};
    u33 c_fma_seg32{0};
    u17 c_fma_seg16{0};
    u9 c_fma_seg8a{0}, c_fma_seg8b{0};

    bool c_req_ready{true};
    bool c_resp_valid{false};
    u359 c_resp_result{0};
};

#endif  // SCSRC_CORE_FPUARITHMETIC_H
