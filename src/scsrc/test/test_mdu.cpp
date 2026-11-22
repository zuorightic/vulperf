// SystemC unit test for scsrc/core/MDU.h.
//
// Mirrors svsrcnew/test semantics: exact response age, `remaining` countdown
// (six bits, saturating at 63), input rejection while busy, output
// backpressure hold, W sign extension, and randomized reference arithmetic
// for all eight RV64M operations. The pipelined datapath answers after 52
// cycles for the multiply family and 68 cycles for DIV/REM/REMU.
#include "MDU.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
#include <systemc>

using sc_core::sc_signal;
using sc_core::sc_module;
using sc_core::sc_module_name;
using sc_core::SC_NS;

struct MDU_TB : sc_module {
    sc_signal<bool> clk{"clk"};
    sc_signal<bool> rstn{"rstn"};
    sc_signal<bool> s1_valid{"s1_valid"};
    sc_signal<bool> s1_ready{"s1_ready"};
    sc_signal<sc_dt::sc_uint<4>> s1_op{"s1_op"};
    sc_signal<bool> s1_word{"s1_word"};
    sc_signal<sc_dt::sc_uint<64>> s1_lhs{"s1_lhs"};
    sc_signal<sc_dt::sc_uint<64>> s1_rhs{"s1_rhs"};
    sc_signal<bool> sn_valid{"sn_valid"};
    sc_signal<bool> sn_ready{"sn_ready"};
    sc_signal<sc_dt::sc_uint<64>> sn_result{"sn_result"};
    sc_signal<bool> busy{"busy"};
    sc_signal<sc_dt::sc_uint<6>> remaining{"remaining"};

    MDU dut{"dut"};

    SC_HAS_PROCESS(MDU_TB);
    explicit MDU_TB(sc_module_name nm) : sc_module(nm) {
        dut.clk(clk);
        dut.rstn(rstn);
        dut.s1_valid(s1_valid);
        dut.s1_ready(s1_ready);
        dut.s1_op(s1_op);
        dut.s1_word(s1_word);
        dut.s1_lhs(s1_lhs);
        dut.s1_rhs(s1_rhs);
        dut.sn_valid(sn_valid);
        dut.sn_ready(sn_ready);
        dut.sn_result(sn_result);
        dut.busy(busy);
        dut.remaining(remaining);

        SC_THREAD(clock_gen);
        SC_THREAD(stimulus);
    }

    // 10 ns period: low phase ends with a rising edge at multiples of 10 ns.
    void clock_gen() {
        clk.write(true);
        while (true) {
            wait(5, SC_NS);
            clk.write(false);
            wait(5, SC_NS);
            clk.write(true);
        }
    }

    // Signals driven during the low phase, one rising edge applied.
    void step() {
        wait(clk.posedge_event());
        wait(clk.negedge_event());
    }

    // Let combinational logic and port updates settle while the clock is low.
    void settle() { wait(1, SC_NS); }

    void reset() {
        rstn.write(false);
        s1_valid.write(false);
        sn_valid.write(false);
        s1_op.write(0);
        s1_word.write(false);
        s1_lhs.write(0);
        s1_rhs.write(0);
        wait(clk.negedge_event());
        step();
        rstn.write(true);
        settle();
    }

    uint64_t run(uint8_t op, bool word, uint64_t lhs, uint64_t rhs, unsigned max_cycles = 80) {
        const unsigned ready_age = op <= 4 ? 52 : 68;
        assert(!busy.read() && s1_ready.read() && !sn_ready.read());
        s1_op.write(op);
        s1_word.write(word);
        s1_lhs.write(lhs);
        s1_rhs.write(rhs);
        s1_valid.write(true);
        sn_valid.write(false);
        settle();
        assert(s1_ready.read());
        step();  // accepting edge; the next low phase is the first busy cycle
        s1_valid.write(false);
        for (unsigned cycle = 0; cycle < max_cycles; ++cycle) {
            sn_valid.write(true);
            settle();
            assert(busy.read() && !s1_ready.read());
            const unsigned expected_remaining = ready_age - cycle > 63
                                                    ? 63
                                                    : ready_age - cycle;
            assert(remaining.read() == expected_remaining);
            assert(bool(sn_ready.read()) == (cycle + 1 == ready_age));
            if (sn_ready.read()) {
                const uint64_t result = sn_result.read().to_uint64();
                sn_valid.write(false);
                s1_valid.write(true);
                s1_lhs.write(123);
                s1_rhs.write(456);
                s1_op.write(1);
                // Held response: the offered request must stay rejected.
                for (int i = 0; i < 3; ++i) {
                    step();
                    assert(sn_ready.read() && !s1_ready.read() && busy.read());
                    assert(sn_result.read().to_uint64() == result);
                    assert(remaining.read() == 1);
                }
                sn_valid.write(true);
                step();
                sn_valid.write(false);
                s1_valid.write(false);
                settle();
                assert(!busy.read() && s1_ready.read() && !sn_ready.read());
                assert(remaining.read() == 0);
                return result;
            }
            step();
        }
        assert(false && "MDU did not respond within its architectural latency");
        return 0;
    }

    void stimulus() {
        reset();

        // RV64M encodings: MUL=1, DIV=5, REM=7.
        assert(run(1, false, 7, 9) == 63);
        assert(run(5, false, static_cast<uint64_t>(-101), 9) == static_cast<uint64_t>(-11));
        assert(run(7, false, static_cast<uint64_t>(-101), 9) == static_cast<uint64_t>(-2));
        assert(run(5, true, 0x80000000ull, 0xffffffffull) == 0xffffffff80000000ull);

        std::mt19937_64 rng(911);
        unsigned long checked = 0;
        for (unsigned op = 1; op <= 8; ++op) {
            for (unsigned w = 0; w < 2; ++w) {
                if (w && op >= 2 && op <= 4) continue;
                for (int i = 0; i < 200; ++i) {
                    uint64_t a = rng(), b = rng(), expected = 0;
                    if (i == 0) b = 0;
                    if (i == 1) {
                        a = w ? 0x80000000ull : 0x8000000000000000ull;
                        b = ~0ull;
                    }
                    const uint64_t x = w ? uint32_t(a) : a;
                    const uint64_t y = w ? uint32_t(b) : b;
                    if (op == 1) {
                        expected = x * y;
                    } else if (op <= 4) {
                        const unsigned __int128 p = static_cast<unsigned __int128>(x) * y;
                        expected = uint64_t(p >> 64);
                        if (op <= 3 && (x >> 63)) expected -= y;
                        if (op == 2 && (y >> 63)) expected -= x;
                    } else if (op == 6 || op == 8) {
                        expected = y ? (op == 6 ? x / y : x % y) : (op == 6 ? ~0ull : x);
                    } else {
                        const int64_t sx = w ? int64_t(int32_t(x)) : int64_t(x);
                        const int64_t sy = w ? int64_t(int32_t(y)) : int64_t(y);
                        if (!sy) expected = op == 5 ? ~0ull : uint64_t(sx);
                        else if (sx == INT64_MIN && sy == -1) expected = op == 5 ? uint64_t(sx) : 0;
                        else expected = op == 5 ? uint64_t(sx / sy) : uint64_t(sx % sy);
                    }
                    if (w) expected = uint64_t(int64_t(int32_t(expected)));
                    const uint64_t got = run(uint8_t(op), w != 0, a, b);
                    if (got != expected) {
                        std::cerr << "MDU op=" << op << " word=" << w << " lhs=" << std::hex << a
                                  << " rhs=" << b << " got=" << got << " expected=" << expected
                                  << std::dec << '\n';
                        std::exit(1);
                    }
                    ++checked;
                }
            }
        }

        // Reset must clear a busy unit, matching the SV asynchronous reset.
        s1_valid.write(true);
        s1_op.write(5);
        s1_word.write(false);
        s1_lhs.write(100);
        s1_rhs.write(7);
        settle();
        step();
        s1_valid.write(false);
        assert(busy.read());
        rstn.write(false);
        settle();
        step();
        assert(!busy.read() && s1_ready.read() && !sn_ready.read() && remaining.read() == 0);
        rstn.write(true);
        settle();
        assert(run(1, false, 6, 7) == 42);

        std::cout << "MDU: " << checked
                  << " randomized + directed operations, exact latency/backpressure/reset PASS\n";
        sc_core::sc_stop();
    }
};

// SystemC entry point: the library's default `main` calls `sc_main`.
int sc_main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    sc_core::sc_set_time_resolution(1, sc_core::SC_NS);
    MDU_TB tb("tb");
    sc_core::sc_start();
    return 0;
}
