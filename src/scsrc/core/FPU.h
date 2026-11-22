// Synthesizable SystemC mirror of svsrcnew/FPU.sv.
//
// Single in-flight RV64FD unit. `seq()` is the `always_ff` state machine,
// `comb()` holds the module-local combinational functions. Every long
// combinational cone of the original three-stage FPU is split into explicit
// one-step-per-clock states: the FADD/FSUB, FMUL and fused pipelines live in
// the FPUArithmetic submodule, conversions run through CVT_*, and the shared
// normalizer/packer walks the PACK_* sequence. Response latency and the child
// handshakes follow the SV reference exactly.
//
// The child FPDivSqrt keeps the fixed 64-iteration response latency.
#ifndef SCSRC_CORE_FPU_H
#define SCSRC_CORE_FPU_H

#include <systemc>

#include "FPDivSqrt.h"
#include "FPUArithmetic.h"

SC_MODULE(FPU) {
    using u2    = sc_dt::sc_uint<2>;
    using u3    = sc_dt::sc_uint<3>;
    using u5    = sc_dt::sc_uint<5>;
    using u8    = sc_dt::sc_uint<8>;
    using u11   = sc_dt::sc_uint<11>;
    using u32   = sc_dt::sc_uint<32>;
    using u53   = sc_dt::sc_uint<53>;
    using u64   = sc_dt::sc_uint<64>;
    using u106  = sc_dt::sc_biguint<106>;
    using u128  = sc_dt::sc_biguint<128>;
    using u154  = sc_dt::sc_biguint<154>;
    using u224_t = sc_dt::sc_biguint<224>;
    using u256  = sc_dt::sc_biguint<256>;
    using u359  = sc_dt::sc_biguint<359>;
    using s32   = sc_dt::sc_int<32>;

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

    struct intermediate_t {
        bool direct{false};
        u64 value{0};
        u5 flags{0};
        bool sign{false};
        u256 magnitude{0};
        s32 scale{0};
    };

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_in<bool> s1_valid{"s1_valid"};
    sc_core::sc_out<bool> s1_ready{"s1_ready"};
    sc_core::sc_in<u32> s1_inst{"s1_inst"};
    sc_core::sc_in<u64> s1_rs1{"s1_rs1"};
    sc_core::sc_in<u64> s1_rs2{"s1_rs2"};
    sc_core::sc_in<u64> s1_rs3{"s1_rs3"};
    sc_core::sc_in<u8>  s1_frm{"s1_frm"};
    sc_core::sc_in<bool> sn_valid{"sn_valid"};
    sc_core::sc_out<bool> sn_ready{"sn_ready"};
    sc_core::sc_out<bool> busy{"busy"};
    sc_core::sc_out<u64> sn_result{"sn_result"};
    sc_core::sc_out<u5> sn_fflags{"sn_fflags"};

    FPDivSqrt iterative_divsqrt{"iterative_divsqrt"};
    FPUArithmetic arithmetic{"arithmetic"};

    SC_CTOR(FPU) {
        iterative_divsqrt.clk(clk);
        iterative_divsqrt.rstn(rstn);
        iterative_divsqrt.req_valid(ds_req_valid);
        iterative_divsqrt.req_ready(ds_req_ready);
        iterative_divsqrt.req_sqrt(ds_req_sqrt);
        iterative_divsqrt.req_sign(ds_req_sign);
        iterative_divsqrt.req_significand_a(ds_req_a);
        iterative_divsqrt.req_significand_b(ds_req_b);
        iterative_divsqrt.req_scale(ds_req_scale);
        iterative_divsqrt.resp_valid(ds_resp_valid);
        iterative_divsqrt.resp_ready(ds_resp_ready);
        iterative_divsqrt.resp_sign(ds_resp_sign);
        iterative_divsqrt.resp_magnitude(ds_resp_magnitude);
        iterative_divsqrt.resp_scale(ds_resp_scale);
        iterative_divsqrt.busy(ds_busy);

        arithmetic.clk(clk);
        arithmetic.rstn(rstn);
        arithmetic.req_valid(ar_req_valid);
        arithmetic.req_ready(ar_req_ready);
        arithmetic.req_class(ar_req_class);
        arithmetic.req_neg_product(ar_req_neg_product);
        arithmetic.req_neg_c(ar_req_neg_c);
        arithmetic.req_d(ar_req_d);
        arithmetic.req_rm(ar_req_rm);
        arithmetic.req_a(ar_req_a);
        arithmetic.req_b(ar_req_b);
        arithmetic.req_c(ar_req_c);
        arithmetic.resp_valid(ar_resp_valid);
        arithmetic.resp_ready(ar_resp_ready);
        arithmetic.resp_result(ar_resp_result);

        SC_METHOD(eval);
        sensitive << clk.pos() << s1_valid << s1_inst << s1_rs1 << s1_rs2 << s1_rs3 << s1_frm
                  << sn_valid << ds_req_ready << ds_resp_valid << ds_resp_sign
                  << ds_resp_magnitude << ds_resp_scale
                  << ar_req_ready << ar_resp_valid << ar_resp_result;
    }

    // State encoding matches svsrcnew/FPU.sv: the arithmetic pipeline states
    // live in FPUArithmetic, ARITH_WAIT reuses the freed encoding.
    enum state_t {
        IDLE = 0, COMPUTE = 1, ARITH_WAIT = 2,
        CVT_PREP = 32, CVT_SHIFT = 33, CVT_GS = 34, CVT_RND = 35,
        CVT_RND_HI = 36, CVT_LIMIT = 37,
        DIV_PRESPEC0 = 38, DIV_PRESPEC1 = 39, DIV_START = 40,
        PACK_IN = 41, PACK_LOD = 42, PACK_EXP = 43,
        PACK_S0 = 44, PACK_SHIFT = 45,
        PACK_SHIFT_1 = 46, PACK_SHIFT_2 = 47, PACK_SHIFT_4 = 48,
        PACK_SHIFT_8 = 49, PACK_SHIFT_16 = 50, PACK_SHIFT_32 = 51,
        PACK_SHIFT_64 = 52, PACK_SHIFT_128 = 53,
        PACK_S2 = 54, PACK_S3 = 55, PACK_S3_HIGH = 56, PACK_S4 = 57,
        PACK_S5 = 58, RESPONSE = 59, ITERATE = 60
    };

    // ------------------------------------------------------------ constants
    static constexpr unsigned RNE = 0, RDN = 2, RUP = 3, RMM = 4;

    // -------------------------------------------------------------- helpers
    template <class T>
    static bool bit(const T& b) {
        return b.to_bool();
    }

    static u64 sext32(const sc_dt::sc_uint<32>& x) {
        u64 r = u64(x);
        if (bit(x[31])) r = u64(r | u64(0xffffffff00000000ull));
        return r;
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

    static operand_t decode_operand(const u64& bits, bool d) {
        u64 raw = bits;
        if (!d && (bits.range(63, 32) != u32(0xffffffffu)))
            raw = u64(0x000000007fc00000ull);
        operand_t u{};
        u.raw = d ? raw : u64(raw.range(31, 0));
        if (d) {
            const bool impl = (raw.range(62, 52) != u11(0));
            u.sign = bit(raw[63]);
            u.zero = (raw.range(62, 0) == 0);
            u.inf = (raw.range(62, 0) == sc_dt::sc_biguint<63>(0x7ff0000000000000ull));
            u.nan = raw.range(62, 52).and_reduce() && raw.range(51, 0).or_reduce();
            u.snan = u.nan && !bit(raw[51]);
            u.exponent = (raw.range(62, 52) == 0)
                             ? s32(-1022)
                             : s32(s32(u11(raw.range(62, 52))) - 1023);
            u.sig = u53((u53(impl ? 1 : 0) << 52) | u53(raw.range(51, 0)));
        } else {
            const bool impl = (raw.range(30, 23) != u8(0));
            u.sign = bit(raw[31]);
            u.zero = (raw.range(30, 0) == 0);
            u.inf = (raw.range(30, 0) == sc_dt::sc_biguint<31>(0x7f800000ull));
            u.nan = raw.range(30, 23).and_reduce() && raw.range(22, 0).or_reduce();
            u.snan = u.nan && !bit(raw[22]);
            u.exponent = (raw.range(30, 23) == 0) ? s32(-126)
                                                  : s32(s32(u8(raw.range(30, 23))) - 127);
            u.sig = u53((u53(impl ? 1 : 0) << 23) | u53(raw.range(22, 0)));
        }
        return u;
    }

    static intermediate_t misc_calc(const operand_t& a, const operand_t& b, const u8& operation,
                                    const u3& funct3, const u64& rs1, bool is_double) {
        intermediate_t r{};
        const u64 raw_a = a.raw, raw_b = b.raw;
        const u64 sign_mask = is_double ? u64(0x8000000000000000ull) : u64(0x0000000080000000ull);
        const u64 mag_a = u64(raw_a & u64(~sign_mask));
        const u64 mag_b = u64(raw_b & u64(~sign_mask));
        const bool eq = (a.zero && b.zero) || (raw_a == raw_b);
        const bool lt = !(a.zero && b.zero) &&
                        (a.sign != b.sign ? a.sign : (a.sign ? (mag_a > mag_b) : (mag_a < mag_b)));
        const bool chosen_sign =
            (funct3 == 0) ? b.sign : ((funct3 == 1) ? !b.sign : (a.sign ^ b.sign));
        int class_bit = 0;
        if (a.inf) class_bit = a.sign ? 0 : 7;
        else if (a.nan) class_bit = a.snan ? 8 : 9;
        else if (a.zero) class_bit = a.sign ? 3 : 4;
        else if ((is_double ? (raw_a.range(62, 52) == 0) : (raw_a.range(30, 23) == 0)))
            class_bit = a.sign ? 2 : 5;
        else class_bit = a.sign ? 1 : 6;

        u64 result = canonical_nan(is_double);
        u5 flags = u5(0x10);
        if (operation == u8(0x04)) {
            result = u64(u64(mag_a) | (chosen_sign ? sign_mask : u64(0)));
            if (!is_double) result.range(63, 32) = u32(0xffffffffu);
            flags = u5(0);
        } else if (operation == u8(0x05)) {
            flags = u5((a.snan || b.snan) ? 0x10 : 0);
            if (a.nan && b.nan) result = canonical_nan(is_double);
            else if (a.nan) result = raw_b;
            else if (b.nan) result = raw_a;
            else if (a.zero && b.zero)
                result = signed_zero((funct3 == 1) ? (a.sign && b.sign) : (a.sign || b.sign),
                                     is_double);
            else result = ((funct3 == 1) ? (!lt && !eq) : lt) ? raw_a : raw_b;
            if (!is_double) result.range(63, 32) = u32(0xffffffffu);
        } else if (operation == u8(0x14)) {
            if (a.nan || b.nan) {
                result = u64(0);
                flags = u5((funct3 != 2 || a.snan || b.snan) ? 0x10 : 0);
            } else {
                const bool value = (funct3 == 2) ? eq : ((funct3 == 1) ? lt : (lt || eq));
                result = u64(value ? 1 : 0);
                flags = u5(0);
            }
        } else if (operation == u8(0x1c)) {
            result = (funct3 == 1) ? u64(u64(1) << class_bit)
                                   : (is_double ? rs1 : sext32(rs1.range(31, 0)));
            flags = u5(0);
        } else if (operation == u8(0x1e)) {
            result = is_double ? rs1 : u64(0xffffffff00000000ull | rs1.range(31, 0));
            flags = u5(0);
        }

        r.direct = true;
        r.value = result;
        r.flags = flags;
        r.sign = false;
        r.magnitude = u256(0);
        r.scale = s32(0);
        return r;
    }

    // Ten-bit position encoding {valid, value[7:0]} used by the packer's
    // hierarchical highest-set-bit search.
    struct chunk_pos_t {
        bool valid{false};
        unsigned value{0};
    };

    // Highest set bit of a 256-bit magnitude via 16x16/8/4/2/1 multiplexers.
    static unsigned pack_highest_set_bit(const u256& value) {
        chunk_pos_t chunk_pos[16];
        chunk_pos_t pair_pos[8];
        chunk_pos_t quad_pos[4];
        chunk_pos_t octet_pos[2];
        for (int chunk_index = 0; chunk_index < 16; ++chunk_index) {
            chunk_pos[chunk_index] = chunk_pos_t{};
            for (int bit_index = 0; bit_index < 16; ++bit_index) {
                if (bit(value[chunk_index * 16 + bit_index])) {
                    chunk_pos[chunk_index].valid = true;
                    chunk_pos[chunk_index].value =
                        static_cast<unsigned>((chunk_index << 4) | bit_index) & 0xffu;
                }
            }
        }
        for (int pair_index = 0; pair_index < 8; ++pair_index) {
            pair_pos[pair_index] = chunk_pos[2 * pair_index + 1].valid
                                       ? chunk_pos[2 * pair_index + 1]
                                       : chunk_pos[2 * pair_index];
        }
        for (int quad_index = 0; quad_index < 4; ++quad_index) {
            quad_pos[quad_index] = pair_pos[2 * quad_index + 1].valid
                                       ? pair_pos[2 * quad_index + 1]
                                       : pair_pos[2 * quad_index];
        }
        for (int octet_index = 0; octet_index < 2; ++octet_index) {
            octet_pos[octet_index] = quad_pos[2 * octet_index + 1].valid
                                         ? quad_pos[2 * octet_index + 1]
                                         : quad_pos[2 * octet_index];
        }
        const chunk_pos_t selected = octet_pos[1].valid ? octet_pos[1] : octet_pos[0];
        return selected.valid ? selected.value : 0u;
    }

    // ---------------------------------------------------------------- comb
    void comb() {
        const u32 inst_r = inst;
        c_op = u8(inst_r.range(31, 27));
        c_f7 = u8(inst_r.range(31, 25));  // {1'b0, inst[31:25]}
        c_f3 = u3(inst_r.range(14, 12));
        const u8 opcode = u8(inst_r.range(6, 0));
        c_fused = (opcode == u8(0x43)) || (opcode == u8(0x47)) || (opcode == u8(0x4b)) ||
                  (opcode == u8(0x4f));

        const u32 s1_inst_r = s1_inst.read();
        const u8 s1_opcode = u8(s1_inst_r.range(6, 0));
        c_input_fused = (s1_opcode == u8(0x43)) || (s1_opcode == u8(0x47)) ||
                        (s1_opcode == u8(0x4b)) || (s1_opcode == u8(0x4f));
        c_input_d = c_input_fused ? (s1_inst_r.range(26, 25) == 1) : bit(s1_inst_r[25]);
        c_input_rm = (s1_inst_r.range(14, 12) == 7)
                         ? u8(s1_frm.read())
                         : u8(s1_inst_r.range(14, 12));  // {5'd0, inst[14:12]}
        c_divop = (inst_r.range(6, 0) == 0x53) && (c_op == u8(3));
        c_sqrtop = (inst_r.range(6, 0) == 0x53) && (c_op == u8(11));

        // Same priority as FPUDivSqrtPrepare.hpp, including negative quiet NaNs.
        c_immediate = true;
        c_prepared = canonical_nan(d);
        c_pf = u5(0);
        c_prepare_sign = c_sqrtop ? false : (a.sign ^ b.sign);
        c_prepare_scale = c_sqrtop ? s32(s32(a.exponent) - (d ? 52 : 23))
                                   : s32(s32(a.exponent) - s32(b.exponent));
        if (c_sqrtop) {
            if (a.snan) c_pf = u5(16);
            else if (a.nan) c_pf = u5(0);
            else if (a.sign && !a.zero) c_pf = u5(16);
            else if (a.inf) c_prepared = infinity(false, d);
            else if (a.zero) c_prepared = signed_zero(a.sign, d);
            else c_immediate = false;
        } else {
            if (a.snan || b.snan) c_pf = u5(16);
            else if (a.nan || b.nan) c_pf = u5(0);
            else if ((a.zero && b.zero) || (a.inf && b.inf)) c_pf = u5(16);
            else if (a.inf) c_prepared = infinity(c_prepare_sign, d);
            else if (b.inf) c_prepared = signed_zero(c_prepare_sign, d);
            else if (b.zero) {
                c_prepared = infinity(c_prepare_sign, d);
                c_pf = u5(8);
            } else if (a.zero) {
                c_prepared = signed_zero(c_prepare_sign, d);
            } else {
                c_immediate = false;
            }
        }

        // Stage 2 for the non-arithmetic, non-convert remainder (misc ops).
        c_misc_next = misc_calc(a, b, c_op, c_f3, x, d);

        // Arithmetic submodule request class.
        c_arith_class = c_fused ? u2(3) : (c_op == u8(2) ? u2(2) : (c_op == u8(1) ? u2(1) : u2(0)));
        c_arith_class_valid = c_fused || c_op == u8(0) || c_op == u8(1) || c_op == u8(2);

        // Conversion datapath (op 8, 24, 26).
        c_cvt_source_double = (c_op == u8(0x08)) ? !bit(c_f7[0]) : d;
        c_cvt_dest_double = (c_op == u8(0x08)) ? bit(c_f7[0]) : d;
        {
            const u5 rs2_field = u5(inst_r.range(24, 20));
            c_cvt_word_int = (rs2_field == u5(0)) || (rs2_field == u5(1));
            c_cvt_unsigned_int = (rs2_field == u5(1)) || (rs2_field == u5(3));
        }
        c_cvt_width = c_cvt_word_int ? 32 : 64;
        c_cvt_int_bits = u64(x & (c_cvt_word_int ? u64(0xffffffffull) : u64(~0ull)));
        c_cvt_prep_magnitude = u256(a.sig);
        c_cvt_prep_scale = s32(s32(a.exponent) - (c_cvt_source_double ? 52 : 23));
        c_cvt_prep_invalid = a.nan || a.inf;
        c_cvt_prep_sign = a.sign;
        c_cvt_prep_direct = true;
        c_cvt_direct_value = canonical_nan(d);
        c_cvt_prep_direct_flags = u5(0x10);
        if (c_op == u8(0x08)) {
            c_cvt_direct_value = canonical_nan(c_cvt_dest_double);
            c_cvt_prep_direct_flags = a.snan ? u5(0x10) : u5(0);
            if (a.nan) c_cvt_prep_direct = true;
            else if (a.inf) c_cvt_direct_value = infinity(a.sign, c_cvt_dest_double);
            else if (a.zero) c_cvt_direct_value = signed_zero(a.sign, c_cvt_dest_double);
            else c_cvt_prep_direct = false;
        } else if (c_op == u8(0x1a)) {
            c_cvt_prep_direct = false;
            c_cvt_prep_sign = (!c_cvt_unsigned_int) &&
                              bit(c_cvt_int_bits[c_cvt_word_int ? 31 : 63]);
            const u64 mask = c_cvt_word_int ? u64(0xffffffffull) : u64(~0ull);
            const u64 abs_bits = c_cvt_prep_sign ? u64((u64(0) - c_cvt_int_bits) & mask)
                                                 : c_cvt_int_bits;
            c_cvt_abs_bits = abs_bits;
            c_cvt_prep_magnitude = u256(abs_bits);
            c_cvt_prep_scale = s32(0);
        } else if (c_op == u8(0x18)) {
            c_cvt_prep_direct = false;
        }

        {
            const s32 scale = st_cvt_scale;
            c_cvt_shift_amt = (scale >= 0) ? u32(0)
                              : ((-scale) >= 256 ? u32(256) : u32(-scale));
            if (scale >= 0) {
                c_cvt_shifted_comb = (scale >= 256) ? u256(0)
                                                    : u256(st_cvt_magnitude << scale.to_uint());
                c_cvt_shift_comb = s32(0);
            } else {
                c_cvt_shift_comb = s32(-scale);
                c_cvt_shifted_comb = (c_cvt_shift_comb < 256)
                                         ? u256(st_cvt_magnitude >> c_cvt_shift_amt.to_uint())
                                         : u256(0);
            }
        }
        c_cvt_carry_lo = st_cvt_increment_q && (st_cvt_integer_mag.range(31, 0) == u32(0));

        // Sticky/guard use the registered shift amount.
        if (st_cvt_shift > 256) {
            c_cvt_sticky_comb = st_cvt_magnitude.or_reduce();
        } else if (st_cvt_shift != 0) {
            // OR of magnitude bits below the guard bit: bits [shift-2 : 0].
            bool acc = false;
            const unsigned limit = static_cast<unsigned>(st_cvt_shift.to_uint()) - 1;
            for (unsigned i = 0; i < limit && i < 256; ++i) acc = acc || bit(st_cvt_magnitude[i]);
            c_cvt_sticky_comb = acc;
        } else {
            c_cvt_sticky_comb = false;
        }
        c_cvt_guard_comb = (st_cvt_shift != 0 && st_cvt_shift <= 256)
                               ? bit(st_cvt_magnitude[st_cvt_shift.to_uint() - 1])
                               : false;
        c_cvt_inexact_comb = c_cvt_guard_comb || c_cvt_sticky_comb;
        c_cvt_increment_comb =
            (rm == u3(0) && c_cvt_guard_comb &&
             (c_cvt_sticky_comb || bit(st_cvt_integer_mag[0]))) ||
            (rm == u3(2) && a.sign && c_cvt_inexact_comb) ||
            (rm == u3(3) && !a.sign && c_cvt_inexact_comb) ||
            (rm == u3(4) && c_cvt_guard_comb);

        c_cvt_signed_limit = u256(u256(1) << (c_cvt_width - 1));
        c_cvt_unsigned_limit = u256(u256(u256(1) << c_cvt_width.to_uint()) - 1);
        c_cvt_limit_invalid = st_cvt_invalid;
        if (c_cvt_unsigned_int) {
            if ((a.sign && st_cvt_integer_mag.or_reduce()) ||
                st_cvt_integer_mag > c_cvt_unsigned_limit)
                c_cvt_limit_invalid = true;
        } else if ((!a.sign && st_cvt_integer_mag >= c_cvt_signed_limit) ||
                   (a.sign && st_cvt_integer_mag > c_cvt_signed_limit)) {
            c_cvt_limit_invalid = true;
        }
        // Final encoding: negative results are negated and then sign-extended
        // for the word cases, exactly as the single-cycle converter did.
        if (c_cvt_limit_invalid) {
            if (c_cvt_unsigned_int)
                c_cvt_final_value = (a.sign && !a.nan)
                                        ? u64(0)
                                        : (c_cvt_word_int ? u64(0xffffffffull) : u64(~0ull));
            else if (a.sign && !a.nan)
                c_cvt_final_value = c_cvt_word_int ? u64(0x80000000ull)
                                                   : u64(0x8000000000000000ull);
            else
                c_cvt_final_value = c_cvt_word_int ? u64(0x7fffffffull)
                                                   : u64(0x7fffffffffffffffull);
        } else {
            const u64 mag_low = u64(st_cvt_integer_mag.range(63, 0));
            c_cvt_final_value = st_cvt_sign_q ? u64(u64(0) - mag_low) : mag_low;
        }
        if (c_cvt_word_int) c_cvt_final_value = sext32(c_cvt_final_value.range(31, 0));
        c_cvt_final_flags = c_cvt_limit_invalid ? u5(0x10) : u5(st_cvt_inexact ? 1 : 0);

        // Shared packer: precision/limits and stage helpers.
        c_pack_precision = d ? 53 : 24;
        c_pack_fraction_bits = c_pack_precision - 1;
        c_pack_emin = d ? -1022 : -126;
        c_pack_emax = d ? 1023 : 127;
        c_pack_bias = d ? 1023 : 127;
        c_pack0_exponent_comb = s32(s32(st_pack_scale) +
                                    s32(u32(st_pack0_msb_q.to_uint())));
        c_pack0_target_scale = (st_pack_exponent >= c_pack_emin)
                                   ? s32(st_pack_exponent - c_pack_fraction_bits)
                                   : s32(c_pack_emin - c_pack_fraction_bits);
        c_pack0_signed_shift = s32(st_pack0_target_scale_q - st_pack_scale);

        c_pack3_increment =
            (rm == u3(0) && st_pack_guard &&
             (st_pack_sticky_q || bit(st_pack_rounded[0]))) ||
            (rm == u3(2) && st_pack_sign && (st_pack_guard || st_pack_sticky_q)) ||
            (rm == u3(3) && !st_pack_sign && (st_pack_guard || st_pack_sticky_q)) ||
            (rm == u3(4) && st_pack_guard);

        if (bit(st_pack_rounded[c_pack_precision.to_uint()])) {
            c_pack4_rounded = u256(st_pack_rounded >> 1);
            c_pack4_exponent = s32(st_pack_exponent + 1);
        } else {
            c_pack4_rounded = st_pack_rounded;
            c_pack4_exponent = st_pack_exponent;
        }

        {
            const bool pack5_normal = bit(st_pack_rounded[c_pack_fraction_bits.to_uint()]);
            u64 pack5_value = d ? u64(u64(st_pack_sign ? 1 : 0) << 63)
                                : u64(0xffffffff00000000ull | (u64(st_pack_sign ? 1 : 0) << 31));
            u5 pack5_flags = u5(0);
            if (st_pack_exponent > c_pack_emax) {
                pack5_flags = u5(0b00101);
                if (rm == u3(0) || rm == u3(4) || (rm == u3(3) && !st_pack_sign) ||
                    (rm == u3(2) && st_pack_sign))
                    pack5_value = d ? u64((u64(st_pack_sign ? 1 : 0) << 63) |
                                           u64(0x7ff0000000000000ull))
                                    : u64(0xffffffff00000000ull | (u64(st_pack_sign ? 1 : 0) << 31) |
                                          u64(0x7f800000ull));
                else
                    pack5_value = d ? u64((u64(st_pack_sign ? 1 : 0) << 63) |
                                          u64(0x7fefffffffffffffull))
                                    : u64(0xffffffff7f7fffffull | (u64(st_pack_sign ? 1 : 0) << 31));
            } else if (d) {
                const u64 fraction = u64(st_pack_rounded.range(51, 0));
                const bool normal = pack5_normal;
                const u11 double_exp =
                    normal ? u11(((st_pack_exponent < c_pack_emin) ? c_pack_emin
                                                                   : st_pack_exponent) +
                                 c_pack_bias)
                           : u11(0);
                pack5_value = u64((u64(st_pack_sign ? 1 : 0) << 63) | (u64(double_exp) << 52) |
                                  fraction);
                pack5_flags = u5((st_pack_inexact ? 1u : 0u) |
                                 ((!normal && st_pack_inexact) ? 2u : 0u));
            } else {
                const u64 fraction = u64(st_pack_rounded.range(22, 0));
                const bool normal = pack5_normal;
                const u8 single_exp =
                    normal ? u8(((st_pack_exponent < c_pack_emin) ? c_pack_emin
                                                                  : st_pack_exponent) +
                                c_pack_bias)
                           : u8(0);
                pack5_value = u64(0xffffffff00000000ull | (u64(st_pack_sign ? 1 : 0) << 31) |
                                  (u64(single_exp) << 23) | fraction);
                pack5_flags = u5((st_pack_inexact ? 1u : 0u) |
                                 ((!normal && st_pack_inexact) ? 2u : 0u));
            }
            c_pack5_value = pack5_value;
            c_pack5_flags = pack5_flags;
        }

        if (st_pack_direct) {
            c_packed_result_flags = st_pack_flags;
            c_packed_result_value = st_pack_value;
        } else {
            c_packed_result_flags = c_pack5_flags;
            c_packed_result_value = c_pack5_value;
        }

        // Interface outputs and submodule handshakes.
        c_busy = (state != IDLE);
        c_s1_ready = (state == IDLE);
        c_sn_ready = (state == RESPONSE);

        ds_req_valid.write(state == DIV_START && (c_divop || c_sqrtop) && !c_immediate);
        ds_req_sqrt.write(c_sqrtop);
        ds_req_sign.write(c_prepare_sign);
        ds_req_a.write(u64(a.sig));
        ds_req_b.write(u64(b.sig));
        ds_req_scale.write(c_prepare_scale);
        ds_resp_ready.write(state == ITERATE);

        ar_req_valid.write(state == COMPUTE && c_arith_class_valid);
        ar_req_class.write(c_arith_class);
        ar_req_neg_product.write((opcode == u8(0x4b)) || (opcode == u8(0x4f)));
        ar_req_neg_c.write((opcode == u8(0x47)) || (opcode == u8(0x4f)));
        ar_req_d.write(d);
        ar_req_rm.write(rm);
        ar_req_a.write(pack_operand(a));
        ar_req_b.write(pack_operand(b));
        ar_req_c.write(pack_operand(c));
        ar_resp_ready.write(state == ARITH_WAIT);

        s1_ready.write(c_s1_ready);
        sn_ready.write(c_sn_ready);
        busy.write(c_busy);
        sn_result.write(st_sn_result);
        sn_fflags.write(st_sn_fflags);
    }

    // ---------------------------------------------------------------- seq
    void seq() {
        if (!rstn.read()) {
            state = IDLE;
            inst = 0;
            x = u64(0);
            d = false;
            rm = u3(0);
            a = decode_operand(u64(0), true);
            b = decode_operand(u64(0), true);
            c = decode_operand(u64(0), true);
            computed = intermediate_t{};
            st_sn_result = u64(0);
            st_sn_fflags = u5(0);
            st_div_spec_q = false;
            st_div_spec_value_q = u64(0);
            st_div_spec_flags_q = u5(0);
            st_cvt_magnitude = u256(0);
            st_cvt_scale = s32(0);
            st_cvt_integer_mag = u256(0);
            st_cvt_shift = s32(0);
            st_cvt_invalid = false;
            st_cvt_guard = false;
            st_cvt_sticky = false;
            st_cvt_inexact = false;
            st_cvt_sign_q = false;
            st_cvt_increment_q = false;
            st_pack_direct = false;
            st_pack_value = u64(0);
            st_pack_flags = u5(0);
            st_pack_sign = false;
            st_pack_scale = s32(0);
            st_pack_magnitude = u256(0);
            st_pack_shifted = u256(0);
            st_pack_rounded = u256(0);
            st_pack_exponent = s32(0);
            st_pack_shift_right = false;
            st_pack_shift_wide = false;
            st_pack_shift_exact = false;
            st_pack_shift_remaining = u32(0);
            st_pack_guard = false;
            st_pack_sticky_q = false;
            st_pack_inexact = false;
            st_pack_increment_q = false;
            st_pack0_msb_q = u8(0);
            st_pack0_target_scale_q = s32(0);
        } else {
            switch (state) {
                case IDLE:
                    if (s1_valid.read()) {
                        // Stage 1: decode/unpack, then register operands and controls.
                        const u32 s1_inst_r = s1_inst.read();
                        const bool src_double =
                            (!c_input_fused && (s1_inst_r.range(31, 27) == 8)) ? !c_input_d
                                                                               : c_input_d;
                        a = decode_operand(s1_rs1.read(), src_double);
                        b = decode_operand(s1_rs2.read(), c_input_d);
                        c = decode_operand(s1_rs3.read(), c_input_d);
                        inst = u32(s1_inst_r);
                        x = u64(s1_rs1.read());
                        d = c_input_d;
                        rm = (c_input_rm <= 4) ? u3(c_input_rm.range(2, 0)) : u3(0);
                        state = COMPUTE;
                    }
                    break;
                case COMPUTE:
                    if (c_divop || c_sqrtop) {
                        state = DIV_PRESPEC0;
                    } else if (c_arith_class_valid) {
                        // The request is presented this cycle; the wait state is
                        // entered once the submodule has accepted it.
                        if (ar_req_ready.read()) state = ARITH_WAIT;
                    } else if (c_op == u8(8) || c_op == u8(24) || c_op == u8(26)) {
                        state = CVT_PREP;
                    } else {
                        computed = c_misc_next;
                        state = PACK_IN;
                    }
                    break;
                case ARITH_WAIT:
                    if (ar_resp_valid.read()) {
                        // The submodule presents its intermediate value in the
                        // cycle its producing state is entered.
                        computed = unpack_intermediate(ar_resp_result.read());
                        state = PACK_IN;
                    }
                    break;
                case CVT_PREP:
                    st_cvt_magnitude = c_cvt_prep_magnitude;
                    st_cvt_scale = c_cvt_prep_scale;
                    st_cvt_invalid = c_cvt_prep_invalid;
                    st_cvt_sign_q = c_cvt_prep_sign;
                    st_cvt_integer_mag = u256(0);
                    st_cvt_shift = s32(0);
                    st_cvt_guard = false;
                    st_cvt_sticky = false;
                    st_cvt_inexact = false;
                    if (c_op == u8(0x08)) {
                        if (c_cvt_prep_direct) {
                            computed.direct = true;
                            computed.value = c_cvt_direct_value;
                            computed.flags = c_cvt_prep_direct_flags;
                            computed.sign = a.sign;
                            computed.magnitude = u256(0);
                            computed.scale = s32(0);
                        } else {
                            computed.direct = false;
                            computed.value = u64(0);
                            computed.flags = u5(0);
                            computed.sign = c_cvt_prep_sign;
                            computed.magnitude = c_cvt_prep_magnitude;
                            computed.scale = c_cvt_prep_scale;
                        }
                        state = PACK_IN;
                    } else if (c_op == u8(0x1a)) {
                        computed.direct = false;
                        computed.value = u64(0);
                        computed.flags = u5(0);
                        computed.sign = c_cvt_prep_sign;
                        computed.magnitude = c_cvt_prep_magnitude;
                        computed.scale = c_cvt_prep_scale;
                        state = PACK_IN;
                    } else {
                        computed.direct = false;
                        computed.value = u64(0);
                        computed.flags = u5(0);
                        computed.sign = c_cvt_prep_sign;
                        computed.magnitude = c_cvt_prep_magnitude;
                        computed.scale = c_cvt_prep_scale;
                        state = CVT_SHIFT;
                    }
                    break;
                case CVT_SHIFT:
                    if (!st_cvt_invalid && !a.zero) {
                        if (st_cvt_scale >= 256) {
                            st_cvt_invalid = true;
                            st_cvt_integer_mag = u256(0);
                            st_cvt_shift = s32(0);
                        } else {
                            st_cvt_integer_mag = c_cvt_shifted_comb;
                            st_cvt_shift = c_cvt_shift_comb;
                        }
                    } else {
                        st_cvt_integer_mag = u256(0);
                        st_cvt_shift = s32(0);
                    }
                    state = CVT_GS;
                    break;
                case CVT_GS:
                    st_cvt_guard = c_cvt_guard_comb;
                    st_cvt_sticky = c_cvt_sticky_comb;
                    st_cvt_inexact = c_cvt_guard_comb || c_cvt_sticky_comb;
                    state = CVT_RND;
                    break;
                case CVT_RND:
                    st_cvt_increment_q = c_cvt_increment_comb;
                    if (c_cvt_increment_comb) {
                        const u32 low = u32(st_cvt_integer_mag.range(31, 0));
                        st_cvt_integer_mag.range(31, 0) = u32(low + 1);
                    }
                    state = CVT_RND_HI;
                    break;
                case CVT_RND_HI:
                    if (c_cvt_carry_lo) {
                        const u224_t high = u224_t(st_cvt_integer_mag.range(255, 32));
                        st_cvt_integer_mag.range(255, 32) = u224_t(high + 1);
                    }
                    state = CVT_LIMIT;
                    break;
                case CVT_LIMIT:
                    computed.direct = true;
                    computed.value = c_cvt_final_value;
                    computed.flags = c_cvt_final_flags;
                    computed.sign = a.sign;
                    computed.magnitude = u256(0);
                    computed.scale = s32(0);
                    state = PACK_IN;
                    break;
                case DIV_PRESPEC0:
                    if (c_immediate) {
                        st_div_spec_q = true;
                        st_div_spec_value_q = c_prepared;
                        st_div_spec_flags_q = c_pf;
                        state = DIV_PRESPEC1;
                    } else {
                        st_div_spec_q = false;
                        st_div_spec_value_q = u64(0);
                        st_div_spec_flags_q = u5(0);
                        state = DIV_START;
                    }
                    break;
                case DIV_PRESPEC1:
                    computed.direct = st_div_spec_q;
                    computed.value = st_div_spec_value_q;
                    computed.flags = st_div_spec_flags_q;
                    computed.sign = false;
                    computed.magnitude = u256(0);
                    computed.scale = s32(0);
                    state = PACK_IN;
                    break;
                case DIV_START:
                    if (ds_req_ready.read()) state = ITERATE;
                    break;
                case ITERATE:
                    if (ds_resp_valid.read()) {
                        computed.direct = false;
                        computed.value = u64(0);
                        computed.flags = u5(0);
                        computed.sign = ds_resp_sign.read();
                        computed.magnitude = ds_resp_magnitude.read();
                        computed.scale = ds_resp_scale.read();
                        state = PACK_IN;
                    }
                    break;
                case PACK_IN:
                    st_pack_direct = computed.direct;
                    st_pack_value = computed.value;
                    st_pack_flags = computed.flags;
                    st_pack_sign = computed.sign;
                    st_pack_magnitude = computed.magnitude;
                    st_pack_scale = computed.scale;
                    state = PACK_LOD;
                    break;
                case PACK_LOD:
                    st_pack0_msb_q = u8(pack_highest_set_bit(st_pack_magnitude));
                    state = PACK_EXP;
                    break;
                case PACK_EXP:
                    st_pack_exponent = (st_pack_magnitude == u256(0))
                                           ? c_pack_emin
                                           : c_pack0_exponent_comb;
                    state = PACK_S0;
                    break;
                case PACK_S0:
                    st_pack0_target_scale_q = c_pack0_target_scale;
                    state = PACK_SHIFT;
                    break;
                case PACK_SHIFT: {
                    const int64_t sh = c_pack0_signed_shift.to_int64();
                    const uint64_t mag = static_cast<uint64_t>(sh < 0 ? -sh : sh);
                    if (st_pack_magnitude == u256(0)) {
                        st_pack_exponent = c_pack_emin;
                        st_pack_shift_right = true;
                        st_pack_shift_remaining = u32(0);
                        st_pack_shift_wide = false;
                        st_pack_shift_exact = false;
                    } else {
                        st_pack_shift_right = (c_pack0_signed_shift >= 0);
                        // Shift amounts of 256 or more cannot be produced by
                        // the binary stages; those cases resolve in PACK_S2.
                        st_pack_shift_remaining = u32(mag >= 256 ? 0 : mag);
                        st_pack_shift_wide = (mag >= 256);
                        st_pack_shift_exact = (mag == 256);
                    }
                    st_pack_shifted = st_pack_magnitude;
                    st_pack_guard = false;
                    st_pack_sticky_q = false;
                    state = PACK_SHIFT_1;
                    break;
                }
                case PACK_SHIFT_1:
                    if (bit(st_pack_shift_remaining[0])) {
                        if (st_pack_shift_right) {
                            // The SV sticky OR uses the pre-update guard.
                            const bool new_guard = bit(st_pack_shifted[0]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard;
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 1);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 1);
                        }
                        st_pack_shift_remaining[0] = false;
                    }
                    state = PACK_SHIFT_2;
                    break;
                case PACK_SHIFT_2:
                    if (bit(st_pack_shift_remaining[1])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[1]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               bit(st_pack_shifted[0]);
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 2);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 2);
                        }
                        st_pack_shift_remaining[1] = false;
                    }
                    state = PACK_SHIFT_4;
                    break;
                case PACK_SHIFT_4:
                    if (bit(st_pack_shift_remaining[2])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[3]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               st_pack_shifted.range(2, 0).or_reduce();
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 4);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 4);
                        }
                        st_pack_shift_remaining[2] = false;
                    }
                    state = PACK_SHIFT_8;
                    break;
                case PACK_SHIFT_8:
                    if (bit(st_pack_shift_remaining[3])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[7]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               st_pack_shifted.range(6, 0).or_reduce();
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 8);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 8);
                        }
                        st_pack_shift_remaining[3] = false;
                    }
                    state = PACK_SHIFT_16;
                    break;
                case PACK_SHIFT_16:
                    if (bit(st_pack_shift_remaining[4])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[15]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               st_pack_shifted.range(14, 0).or_reduce();
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 16);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 16);
                        }
                        st_pack_shift_remaining[4] = false;
                    }
                    state = PACK_SHIFT_32;
                    break;
                case PACK_SHIFT_32:
                    if (bit(st_pack_shift_remaining[5])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[31]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               st_pack_shifted.range(30, 0).or_reduce();
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 32);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 32);
                        }
                        st_pack_shift_remaining[5] = false;
                    }
                    state = PACK_SHIFT_64;
                    break;
                case PACK_SHIFT_64:
                    if (bit(st_pack_shift_remaining[6])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[63]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               st_pack_shifted.range(62, 0).or_reduce();
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 64);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 64);
                        }
                        st_pack_shift_remaining[6] = false;
                    }
                    state = PACK_SHIFT_128;
                    break;
                case PACK_SHIFT_128:
                    if (bit(st_pack_shift_remaining[7])) {
                        if (st_pack_shift_right) {
                            const bool new_guard = bit(st_pack_shifted[127]);
                            st_pack_sticky_q = st_pack_sticky_q || st_pack_guard ||
                                               st_pack_shifted.range(126, 0).or_reduce();
                            st_pack_guard = new_guard;
                            st_pack_shifted = u256(st_pack_shifted >> 128);
                        } else {
                            st_pack_shifted = u256(st_pack_shifted << 128);
                        }
                        st_pack_shift_remaining[7] = false;
                    }
                    state = PACK_S2;
                    break;
                case PACK_S2:
                    // |target_scale - scale| >= 256 leaves nothing but the
                    // sticky information, exactly as the single-cycle packer.
                    if (st_pack_shift_wide) {
                        st_pack_rounded = u256(0);
                        if (st_pack_shift_right && st_pack_shift_exact) {
                            st_pack_guard = bit(st_pack_shifted[255]);
                            st_pack_sticky_q = st_pack_shifted.range(254, 0).or_reduce();
                        } else if (st_pack_shift_right) {
                            st_pack_guard = false;
                            st_pack_sticky_q = st_pack_shifted.or_reduce();
                        } else {
                            st_pack_guard = false;
                            st_pack_sticky_q = false;
                        }
                    } else {
                        st_pack_rounded = st_pack_shifted;
                    }
                    state = PACK_S3;
                    break;
                case PACK_S3:
                    if (c_pack3_increment) {
                        const u32 low = u32(st_pack_rounded.range(31, 0));
                        st_pack_rounded.range(31, 0) = u32(low + 1);
                    }
                    st_pack_inexact = st_pack_guard || st_pack_sticky_q;
                    st_pack_increment_q = c_pack3_increment;
                    state = PACK_S3_HIGH;
                    break;
                case PACK_S3_HIGH:
                    if (st_pack_increment_q && st_pack_rounded.range(31, 0) == u32(0)) {
                        const u32 high = u32(st_pack_rounded.range(63, 32));
                        st_pack_rounded.range(63, 32) = u32(high + 1);
                    }
                    state = PACK_S4;
                    break;
                case PACK_S4:
                    st_pack_rounded = c_pack4_rounded;
                    st_pack_exponent = c_pack4_exponent;
                    state = PACK_S5;
                    break;
                case PACK_S5:
                    st_sn_fflags = c_packed_result_flags;
                    st_sn_result = c_packed_result_value;
                    state = RESPONSE;
                    break;
                case RESPONSE:
                    if (sn_valid.read()) state = IDLE;
                    break;
                default:
                    state = IDLE;
                    break;
            }
        }
    }

    void eval() {
        if (clk.posedge()) seq();
        comb();
    }

    // -------------------------------------------------- packing helpers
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

    static intermediate_t unpack_intermediate(const u359& r) {
        intermediate_t v;
        v.direct = r.bit(358);
        v.value = u64(r.range(357, 294));
        v.flags = u5(r.range(293, 289));
        v.sign = r.bit(288);
        v.magnitude = u256(r.range(287, 32));
        v.scale = s32(sc_dt::sc_uint<32>(r.range(31, 0).to_uint64()));
        return v;
    }

    // ------------------------------------------------------------- signals
    sc_core::sc_signal<bool> ds_req_valid{"ds_req_valid"};
    sc_core::sc_signal<bool> ds_req_ready{"ds_req_ready"};
    sc_core::sc_signal<bool> ds_req_sqrt{"ds_req_sqrt"};
    sc_core::sc_signal<bool> ds_req_sign{"ds_req_sign"};
    sc_core::sc_signal<u64> ds_req_a{"ds_req_a"};
    sc_core::sc_signal<u64> ds_req_b{"ds_req_b"};
    sc_core::sc_signal<s32> ds_req_scale{"ds_req_scale"};
    sc_core::sc_signal<bool> ds_resp_valid{"ds_resp_valid"};
    sc_core::sc_signal<bool> ds_resp_ready{"ds_resp_ready"};
    sc_core::sc_signal<bool> ds_resp_sign{"ds_resp_sign"};
    sc_core::sc_signal<u256> ds_resp_magnitude{"ds_resp_magnitude"};
    sc_core::sc_signal<s32> ds_resp_scale{"ds_resp_scale"};
    sc_core::sc_signal<bool> ds_busy{"ds_busy"};

    sc_core::sc_signal<bool> ar_req_valid{"ar_req_valid"};
    sc_core::sc_signal<bool> ar_req_ready{"ar_req_ready"};
    sc_core::sc_signal<u2> ar_req_class{"ar_req_class"};
    sc_core::sc_signal<bool> ar_req_neg_product{"ar_req_neg_product"};
    sc_core::sc_signal<bool> ar_req_neg_c{"ar_req_neg_c"};
    sc_core::sc_signal<bool> ar_req_d{"ar_req_d"};
    sc_core::sc_signal<u3> ar_req_rm{"ar_req_rm"};
    sc_core::sc_signal<u154> ar_req_a{"ar_req_a"};
    sc_core::sc_signal<u154> ar_req_b{"ar_req_b"};
    sc_core::sc_signal<u154> ar_req_c{"ar_req_c"};
    sc_core::sc_signal<bool> ar_resp_valid{"ar_resp_valid"};
    sc_core::sc_signal<bool> ar_resp_ready{"ar_resp_ready"};
    sc_core::sc_signal<u359> ar_resp_result{"ar_resp_result"};

    // ------------------------------------------------------------ registers
    int state{IDLE};
    u32 inst{0};
    u64 x{0};
    bool d{false};
    u3 rm{0};
    operand_t a{}, b{}, c{};
    intermediate_t computed{};
    u64 st_sn_result{0};
    u5 st_sn_fflags{0};
    bool st_div_spec_q{false};
    u64 st_div_spec_value_q{0};
    u5 st_div_spec_flags_q{0};
    u256 st_cvt_magnitude{0};
    s32 st_cvt_scale{0};
    u256 st_cvt_integer_mag{0};
    s32 st_cvt_shift{0};
    bool st_cvt_invalid{false}, st_cvt_guard{false}, st_cvt_sticky{false};
    bool st_cvt_inexact{false}, st_cvt_sign_q{false}, st_cvt_increment_q{false};
    bool st_pack_direct{false};
    u64 st_pack_value{0};
    u5 st_pack_flags{0};
    bool st_pack_sign{false};
    s32 st_pack_scale{0};
    u256 st_pack_magnitude{0}, st_pack_shifted{0}, st_pack_rounded{0};
    s32 st_pack_exponent{0};
    bool st_pack_shift_right{false}, st_pack_shift_wide{false}, st_pack_shift_exact{false};
    u32 st_pack_shift_remaining{0};
    bool st_pack_guard{false}, st_pack_sticky_q{false}, st_pack_inexact{false};
    bool st_pack_increment_q{false};
    u8 st_pack0_msb_q{0};
    s32 st_pack0_target_scale_q{0};

    // -------------------------------------------------- combinational nets
    u8 c_op{0}, c_f7{0}, c_input_rm{0};
    u3 c_f3{0};
    bool c_fused{false}, c_input_d{false}, c_input_fused{false};
    bool c_divop{false}, c_sqrtop{false};
    bool c_immediate{true};
    u64 c_prepared{0};
    u5 c_pf{0};
    bool c_prepare_sign{false};
    s32 c_prepare_scale{0};
    intermediate_t c_misc_next{};
    u2 c_arith_class{0};
    bool c_arith_class_valid{false};
    bool c_cvt_source_double{false}, c_cvt_dest_double{false};
    bool c_cvt_word_int{false}, c_cvt_unsigned_int{false};
    u32 c_cvt_width{32};
    u64 c_cvt_int_bits{0}, c_cvt_abs_bits{0};
    u256 c_cvt_prep_magnitude{0};
    s32 c_cvt_prep_scale{0};
    bool c_cvt_prep_invalid{false}, c_cvt_prep_sign{false}, c_cvt_prep_direct{false};
    u64 c_cvt_direct_value{0};
    u5 c_cvt_prep_direct_flags{0};
    u32 c_cvt_shift_amt{0};
    s32 c_cvt_shift_comb{0};
    u256 c_cvt_shifted_comb{0};
    bool c_cvt_carry_lo{false};
    bool c_cvt_sticky_comb{false}, c_cvt_guard_comb{false}, c_cvt_inexact_comb{false};
    bool c_cvt_increment_comb{false};
    u256 c_cvt_signed_limit{0}, c_cvt_unsigned_limit{0};
    bool c_cvt_limit_invalid{false};
    u64 c_cvt_final_value{0};
    u5 c_cvt_final_flags{0};
    u32 c_pack_precision{53}, c_pack_fraction_bits{52};
    s32 c_pack_emin{0}, c_pack_emax{0}, c_pack_bias{0};
    s32 c_pack0_exponent_comb{0}, c_pack0_target_scale{0}, c_pack0_signed_shift{0};
    bool c_pack3_increment{false};
    u256 c_pack4_rounded{0};
    s32 c_pack4_exponent{0};
    u64 c_pack5_value{0};
    u5 c_pack5_flags{0};
    u64 c_packed_result_value{0};
    u5 c_packed_result_flags{0};
    bool c_s1_ready{true}, c_sn_ready{false}, c_busy{false};
};

#endif  // SCSRC_CORE_FPU_H
