// Synthesizable SystemC mirror of svsrcnew/MDU.sv.
//
// Structure, state and cycle behaviour are a 1:1 translation of the
// SystemVerilog module: `seq()` is the `always_ff` block, `comb()` is the
// `always_comb` block, and every register/width is declared with the same
// SystemC width so simulation truncation matches the RTL bit-for-bit.
//
// Both blocks are evaluated by the single process `eval()`, which is triggered
// by the clock and by every combinational input. `eval()` first applies the
// clock edge (register update), then recomputes the combinational network, so
// the module-port behaviour is that of separate `always_ff`/`always_comb`
// blocks while a signal still has exactly one driver process (SystemC E115).
//
// Blocking RV64M datapath: input and output cycles cannot overlap. The
// internal datapath is fully pipelined: a multiply walks sixteen 16x16 partial
// products through MUL_TERM/MUL_SHIFT/MUL_ACC and a divide walks one restoring
// bit per DIV_RUN cycle.
#ifndef SCSRC_CORE_MDU_H
#define SCSRC_CORE_MDU_H

#include <systemc>

#include <cstdint>

SC_MODULE(MDU) {
    using u2  = sc_dt::sc_uint<2>;
    using u3  = sc_dt::sc_uint<3>;
    using u4  = sc_dt::sc_uint<4>;
    using u6  = sc_dt::sc_uint<6>;
    using u32 = sc_dt::sc_uint<32>;
    using u64 = sc_dt::sc_uint<64>;
    // sc_uint is limited to 64 bits; wider vectors use the arbitrary-precision
    // type, which wraps at the assigned width exactly like the RTL context.
    using u65  = sc_dt::sc_biguint<65>;
    using u128 = sc_dt::sc_biguint<128>;

    // One restoring step per clock: dividend, divisor, remainder, quotient.
    // Mirrors MDU.sv `div_t`.
    struct div_t {
        u64 dividend{0};
        u65 divisor{0};
        u65 remainder{0};
        u64 quotient{0};
    };

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_in<bool> s1_valid{"s1_valid"};
    sc_core::sc_out<bool> s1_ready{"s1_ready"};
    sc_core::sc_in<u4>   s1_op{"s1_op"};
    sc_core::sc_in<bool> s1_word{"s1_word"};
    sc_core::sc_in<u64>  s1_lhs{"s1_lhs"};
    sc_core::sc_in<u64>  s1_rhs{"s1_rhs"};
    sc_core::sc_in<bool> sn_valid{"sn_valid"};
    sc_core::sc_out<bool> sn_ready{"sn_ready"};
    sc_core::sc_out<u64> sn_result{"sn_result"};
    sc_core::sc_out<bool> busy{"busy"};
    sc_core::sc_out<u6>  remaining{"remaining"};

    SC_CTOR(MDU) {
        SC_METHOD(eval);
        sensitive << clk.pos() << s1_valid << s1_op << s1_word << s1_lhs << s1_rhs << sn_valid;
    }

    void eval() {
        if (clk.posedge()) seq();
        comb();
    }

    // ---------------------------------------------------------------- comb
    // Mirrors the always_comb blocks of MDU.sv.
    void comb() {
        // Input-side operand preparation, sampled when IDLE accepts a request.
        const bool op_mul = (s1_op.read() >= MUL) && (s1_op.read() <= MULHU);
        c_input_mul = op_mul;
        c_input_lhs_signed = op_mul ? (!s1_word.read() && (s1_op.read() == MULH || s1_op.read() == MULHSU))
                                    : (s1_op.read() == DIV || s1_op.read() == REM);
        c_input_rhs_signed = op_mul ? (!s1_word.read() && s1_op.read() == MULH)
                                    : (s1_op.read() == DIV || s1_op.read() == REM);
        c_input_mask = s1_word.read() ? u64(0xffffffffull) : u64(~0ull);
        c_input_lhs_bits = u64(s1_lhs.read() & c_input_mask);
        c_input_rhs_bits = u64(s1_rhs.read() & c_input_mask);
        c_input_lhs_neg = c_input_lhs_signed &&
                          bit(s1_word.read() ? c_input_lhs_bits[31] : c_input_lhs_bits[63]);
        c_input_rhs_neg = c_input_rhs_signed &&
                          bit(s1_word.read() ? c_input_rhs_bits[31] : c_input_rhs_bits[63]);

        // Registered-copy operand preparation for PREP.
        c_prep_mask = st_word_q ? u64(0xffffffffull) : u64(~0ull);
        c_prep_lhs_bits = u64(st_lhs_q & c_prep_mask);
        c_prep_rhs_bits = u64(st_rhs_q & c_prep_mask);
        c_prep_lhs_signed = st_multiply
                                ? (!st_word_q && (op_q == MULH || op_q == MULHSU))
                                : (op_q == DIV || op_q == REM);
        c_prep_rhs_signed = st_multiply ? (!st_word_q && op_q == MULH)
                                        : (op_q == DIV || op_q == REM);
        c_prep_lhs_neg = c_prep_lhs_signed &&
                         bit(st_word_q ? c_prep_lhs_bits[31] : c_prep_lhs_bits[63]);
        c_prep_rhs_neg = c_prep_rhs_signed &&
                         bit(st_word_q ? c_prep_rhs_bits[31] : c_prep_rhs_bits[63]);
        c_prep_lhs_mag = c_prep_lhs_neg ? u64((u64(0) - c_prep_lhs_bits) & c_prep_mask)
                                        : c_prep_lhs_bits;
        c_prep_rhs_mag = c_prep_rhs_neg ? u64((u64(0) - c_prep_rhs_bits) & c_prep_mask)
                                        : c_prep_rhs_bits;

        c_div_next = divide_step(st_div_work);

        c_mul_term = u32(u64(lhs_chunk(st_lhs_mag, st_mul_a_index)) *
                         u64(rhs_chunk(st_rhs_mag, st_mul_b_index)));
        c_mul_shift_words = u3(st_mul_a_index + st_mul_b_index);
        c_mul_partial = shifted_partial(st_mul_term_q, c_mul_shift_words);

        c_selected_sext = st_word_q ? sext32(st_selected.range(31, 0)) : st_selected;

        // Debug/status countdown: exact cycles until the stored response,
        // saturating at 63 because the counter is six bits wide.
        unsigned count;
        if (st_state == IDLE) {
            count = 0;
        } else if (st_multiply) {
            const unsigned triple = 3u * ((st_mul_a_index.to_uint() << 2) |
                                          st_mul_b_index.to_uint());
            switch (st_state.to_uint()) {
                case PREP:       count = 52; break;
                case MUL_TERM:   count = 51 - triple; break;
                case MUL_SHIFT:  count = 50 - triple; break;
                case MUL_ACC:    count = 49 - triple; break;
                case MUL_FINISH: count = 3; break;
                case RESULT:     count = 2; break;
                default:         count = 1; break;
            }
        } else {
            switch (st_state.to_uint()) {
                case PREP:       count = 67; break;
                case DIV_RUN:    count = 4 + (63u - st_groups.to_uint()); break;
                case DIV_FINISH: count = 3; break;
                case RESULT:     count = 2; break;
                default:         count = 1; break;
            }
        }
        c_remaining = u6(count > 63u ? 63u : count);

        s1_ready.write(st_state == IDLE);
        sn_ready.write(st_state == RESPONSE);
        busy.write(st_state != IDLE);
        sn_result.write(st_sn_result);
        remaining.write(c_remaining);
    }

    // ---------------------------------------------------------------- seq
    // Mirrors `always_ff @(posedge clk)`: nonblocking semantics are modelled
    // by assigning `st_*` registers exactly once per taken branch.
    void seq() {
        if (!rstn.read()) {
            st_state = IDLE;
            op_q = u4(0);
            st_word_q = false;
            st_multiply = false;
            st_negative_q = false;
            st_dividend_negative_q = false;
            st_zero_q = false;
            st_groups = u6(0);
            st_lhs_q = u64(0);
            st_rhs_q = u64(0);
            st_original = u64(0);
            st_lhs_mag = u64(0);
            st_rhs_mag = u64(0);
            st_mul_a_index = u2(0);
            st_mul_b_index = u2(0);
            st_product = u128(0);
            st_mul_term_q = u32(0);
            st_mul_partial_q = u128(0);
            st_div_work = div_t{};
            st_selected = u64(0);
            st_sn_result = u64(0);
        } else {
            switch (st_state.to_uint()) {
                case IDLE:
                    if (s1_valid.read()) {
                        st_lhs_q = s1_lhs.read();
                        st_rhs_q = s1_rhs.read();
                        op_q = s1_op.read();
                        st_word_q = s1_word.read();
                        st_multiply = c_input_mul;
                        st_state = PREP;
                    }
                    break;
                case PREP:
                    st_lhs_mag = c_prep_lhs_mag;
                    st_rhs_mag = c_prep_rhs_mag;
                    st_negative_q = c_prep_lhs_neg ^ c_prep_rhs_neg;
                    st_original = c_prep_lhs_bits;
                    if (st_multiply) {
                        st_product = u128(0);
                        st_mul_a_index = u2(0);
                        st_mul_b_index = u2(0);
                        st_state = MUL_TERM;
                    } else {
                        st_dividend_negative_q = c_prep_lhs_neg;
                        st_zero_q = (c_prep_rhs_bits == u64(0));
                        st_div_work.dividend = c_prep_lhs_mag;
                        st_div_work.divisor = u65(c_prep_rhs_mag);
                        st_div_work.remainder = u65(0);
                        st_div_work.quotient = u64(0);
                        st_groups = u6(0);
                        st_state = DIV_RUN;
                    }
                    break;
                case MUL_TERM:
                    st_mul_term_q = c_mul_term;
                    st_state = MUL_SHIFT;
                    break;
                case MUL_SHIFT:
                    st_mul_partial_q = c_mul_partial;
                    st_state = MUL_ACC;
                    break;
                case MUL_ACC:
                    st_product = u128(st_product + st_mul_partial_q);
                    if (st_mul_a_index == u2(3) && st_mul_b_index == u2(3))
                        st_state = MUL_FINISH;
                    else
                        st_state = MUL_TERM;
                    if (st_mul_b_index != u2(3)) {
                        st_mul_b_index = u2(st_mul_b_index + 1);
                    } else if (!(st_mul_a_index == u2(3) && st_mul_b_index == u2(3))) {
                        st_mul_b_index = u2(0);
                        st_mul_a_index = u2(st_mul_a_index + 1);
                    }
                    break;
                case MUL_FINISH:
                    if (op_q == MUL || st_word_q) {
                        st_selected = st_negative_q
                                          ? u64(u64(0) - u64(st_product.range(63, 0)))
                                          : u64(st_product.range(63, 0));
                    } else {
                        const u64 low = u64(st_product.range(63, 0));
                        const u64 high = u64(st_product.range(127, 64));
                        st_selected = st_negative_q
                                          ? u64(u64(0) - high -
                                                (low != u64(0) ? u64(1) : u64(0)))
                                          : high;
                    }
                    st_state = RESULT;
                    break;
                case DIV_RUN:
                    st_div_work = c_div_next;
                    // The SV comparison reads the pre-increment groups value.
                    if (st_groups == u6(63)) st_state = DIV_FINISH;
                    st_groups = u6(st_groups + 1);
                    break;
                case DIV_FINISH:
                    if (op_q == REM || op_q == REMU) {
                        st_selected = st_dividend_negative_q
                                          ? u64(u64(0) - u64(st_div_work.remainder.range(63, 0)))
                                          : u64(st_div_work.remainder.range(63, 0));
                    } else {
                        st_selected = st_negative_q ? u64(u64(0) - st_div_work.quotient)
                                                    : u64(st_div_work.quotient);
                    }
                    if (st_zero_q)
                        st_selected = (op_q == REM || op_q == REMU) ? st_original
                                                                    : u64(~0ull);
                    st_state = RESULT;
                    break;
                case RESULT:
                    st_sn_result = c_selected_sext;
                    st_state = RESPONSE;
                    break;
                case RESPONSE:
                    if (sn_valid.read()) st_state = IDLE;
                    break;
                default:
                    st_state = IDLE;
                    break;
            }
        }
    }

    // ----------------------------------------------------------- constants
    static constexpr unsigned MUL = 1, MULH = 2, MULHSU = 3, MULHU = 4;
    static constexpr unsigned DIV = 5, REM = 7, REMU = 8;
    enum state_t { IDLE, PREP, MUL_TERM, MUL_SHIFT, MUL_ACC, MUL_FINISH,
                   DIV_RUN, DIV_FINISH, RESULT, RESPONSE };

    // ------------------------------------------------------------- helpers
    template <class T>
    static bool bit(const T& b) {
        return b.to_bool();
    }

    static u64 sext32(const sc_dt::sc_uint<32>& x) {
        u64 r = u64(x);
        if (x[31].to_bool()) r = u64(r | u64(0xffffffff00000000ull));
        return r;
    }

    // One restoring step: {remainder, dividend[63]} - divisor.
    static div_t divide_step(const div_t& s_in) {
        div_t s = s_in;
        u65 r = u65((s.remainder << 1) | u65(s.dividend[63].to_bool()));
        s.dividend = u64(s.dividend << 1);
        s.quotient = u64(s.quotient << 1);
        if (r >= s.divisor) {
            r = u65(r - s.divisor);
            s.quotient[0] = true;
        }
        s.remainder = r;
        return s;
    }

    static u64 lhs_chunk(const u64& value, const u2& index) {
        switch (index.to_uint()) {
            case 0: return u64(value.range(15, 0));
            case 1: return u64(value.range(31, 16));
            case 2: return u64(value.range(47, 32));
            default: return u64(value.range(63, 48));
        }
    }

    static u64 rhs_chunk(const u64& value, const u2& index) { return lhs_chunk(value, index); }

    static u128 shifted_partial(const u32& partial, const u3& shift_words) {
        const u128 p = u128(partial);
        switch (shift_words.to_uint()) {
            case 0: return u128(p);
            case 1: return u128(p << 16);
            case 2: return u128(p << 32);
            case 3: return u128(p << 48);
            case 4: return u128(p << 64);
            case 5: return u128(p << 80);
            default: return u128(p << 96);
        }
    }

    // -------------------------------------------------------------- state
    u4 st_state{IDLE};
    u4 op_q{0};
    bool st_word_q{false}, st_multiply{false};
    bool st_negative_q{false}, st_dividend_negative_q{false}, st_zero_q{false};
    u6 st_groups{0};
    u64 st_lhs_q{0}, st_rhs_q{0};
    u64 st_original{0};
    u64 st_lhs_mag{0}, st_rhs_mag{0};
    u2 st_mul_a_index{0}, st_mul_b_index{0};
    u128 st_product{0};
    u32 st_mul_term_q{0};
    u128 st_mul_partial_q{0};
    div_t st_div_work{};
    u64 st_selected{0};
    u64 st_sn_result{0};

    // -------------------------------------------------- combinational nets
    bool c_input_mul{false}, c_input_lhs_signed{false}, c_input_rhs_signed{false};
    bool c_input_lhs_neg{false}, c_input_rhs_neg{false};
    u64 c_input_mask{0}, c_input_lhs_bits{0}, c_input_rhs_bits{0};
    bool c_prep_lhs_signed{false}, c_prep_rhs_signed{false};
    bool c_prep_lhs_neg{false}, c_prep_rhs_neg{false};
    u64 c_prep_mask{0}, c_prep_lhs_bits{0}, c_prep_rhs_bits{0};
    u64 c_prep_lhs_mag{0}, c_prep_rhs_mag{0};
    div_t c_div_next{};
    u32 c_mul_term{0};
    u3 c_mul_shift_words{0};
    u128 c_mul_partial{0};
    u64 c_selected_sext{0};
    u6 c_remaining{0};
};

#endif  // SCSRC_CORE_MDU_H
