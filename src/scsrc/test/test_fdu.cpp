// SystemC unit test for scsrc/core/FPDivSqrt.h — the floating divide/sqrt
// unit (FDU) that FPU.h instantiates as its ITERATE stage.
//
// Checks, for both operations:
//   * the fixed 64-iteration response latency (one radix-2 step per clock),
//   * request/response handshake, backpressure hold and idle recovery,
//   * the exact quotient/root and sticky bit against an independent software
//     reference (128-bit integer division and restoring square root), not a
//     re-implementation of the RTL loop.
//
// Operands follow the unit's contract, as used by FPU.h: both significands are
// normalised to [2^52, 2^53), so the integer part of a/b is exactly the single
// bit the RTL resolves in its load cycle.
#include "FPDivSqrt.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <systemc>

using sc_core::sc_module;
using sc_core::sc_module_name;
using sc_core::sc_signal;
using sc_core::SC_NS;

using u64 = sc_dt::sc_uint<64>;
using u128 = sc_dt::sc_biguint<128>;
using u256 = sc_dt::sc_biguint<256>;
using s32 = sc_dt::sc_int<32>;

struct FPDivSqrt_TB : sc_module {
    sc_signal<bool> clk{"clk"};
    sc_signal<bool> rstn{"rstn"};
    sc_signal<bool> req_valid{"req_valid"};
    sc_signal<bool> req_ready{"req_ready"};
    sc_signal<bool> req_sqrt{"req_sqrt"};
    sc_signal<bool> req_sign{"req_sign"};
    sc_signal<u64> req_a{"req_a"};
    sc_signal<u64> req_b{"req_b"};
    sc_signal<s32> req_scale{"req_scale"};
    sc_signal<bool> resp_valid{"resp_valid"};
    sc_signal<bool> resp_ready{"resp_ready"};
    sc_signal<bool> resp_sign{"resp_sign"};
    sc_signal<u256> resp_magnitude{"resp_magnitude"};
    sc_signal<s32> resp_scale{"resp_scale"};
    sc_signal<bool> busy{"busy"};

    FPDivSqrt dut{"dut"};

    bool sqrt_mode{false};
    uint64_t a_value{0}, b_value{0};
    int scale_value{0};

    SC_HAS_PROCESS(FPDivSqrt_TB);
    explicit FPDivSqrt_TB(sc_module_name nm) : sc_module(nm) {
        dut.clk(clk);
        dut.rstn(rstn);
        dut.req_valid(req_valid);
        dut.req_ready(req_ready);
        dut.req_sqrt(req_sqrt);
        dut.req_sign(req_sign);
        dut.req_significand_a(req_a);
        dut.req_significand_b(req_b);
        dut.req_scale(req_scale);
        dut.resp_valid(resp_valid);
        dut.resp_ready(resp_ready);
        dut.resp_sign(resp_sign);
        dut.resp_magnitude(resp_magnitude);
        dut.resp_scale(resp_scale);
        dut.busy(busy);
        SC_THREAD(clock_gen);
        SC_THREAD(stimulus);
    }

    void clock_gen() {
        clk.write(true);
        while (true) {
            wait(5, SC_NS);
            clk.write(false);
            wait(5, SC_NS);
            clk.write(true);
        }
    }

    void step() {
        wait(clk.posedge_event());
        wait(clk.negedge_event());
    }

    void settle() { wait(1, SC_NS); }

    void check(bool ok, const char* what, unsigned detail = 0) {
        if (!ok) {
            std::cerr << "FDU check failed: " << what << " [" << (sqrt_mode ? "sqrt" : "div")
                      << " a=" << std::hex << a_value << " b=" << b_value << std::dec
                      << " scale=" << scale_value << " i=" << detail << "]\n";
            std::exit(1);
        }
    }

    static u128 to_u128(unsigned __int128 v) {
        return u128(u128(uint64_t(v >> 64)) << 64) | u128(uint64_t(v));
    }

    // Restoring square root: returns floor(sqrt(x)) and leaves x - root^2 in x.
    static uint64_t isqrt128(unsigned __int128& x) {
        unsigned __int128 root = 0;
        unsigned __int128 bit = (unsigned __int128)1 << 126;
        while (bit > x) bit >>= 2;
        while (bit) {
            if (x >= root + bit) {
                x -= root + bit;
                root = (root >> 1) + bit;
            } else {
                root >>= 1;
            }
            bit >>= 2;
        }
        return uint64_t(root);
    }

    // Normalised 53-bit significand with the implicit bit set.
    static uint64_t significand(std::mt19937_64& rng) {
        return (rng() & ((1ull << 52) - 1)) | (1ull << 52);
    }

    // One transaction, checking the response age, value and hold behaviour.
    void run(bool sqrt_op, bool sign, uint64_t a, uint64_t b, int scale, unsigned index) {
        sqrt_mode = sqrt_op;
        a_value = a;
        b_value = b;
        scale_value = scale;
        check(req_ready.read() && !busy.read(), "idle before request", index);
        req_sqrt.write(sqrt_op);
        req_sign.write(sign);
        req_a.write(a);
        req_b.write(b);
        req_scale.write(scale);
        req_valid.write(true);
        settle();
        check(req_ready.read(), "request accepted while idle", index);
        step();  // accepting edge: iteration counter is 0 after this edge
        req_valid.write(false);

        // Iteration counter equals (age - 1); the response appears at age 65.
        for (unsigned age = 1; age <= 64; ++age) {
            check(!resp_valid.read() && !req_ready.read() && busy.read(),
                  "busy for the 64 real iterations", age);
            step();
        }
        check(resp_valid.read() && busy.read() && !req_ready.read(), "response at age 65", index);
        check(resp_sign.read() == sign, "sign passthrough", index);

        const u256 magnitude = resp_magnitude.read();
        const int32_t got_scale = int32_t(resp_scale.read().to_int());
        if (sqrt_op) {
            unsigned __int128 radicand = (unsigned __int128)a << ((scale & 1) ? 65 : 64);
            const uint64_t root = isqrt128(radicand);
            const uint64_t expected = root | (radicand != 0 ? 1u : 0u);
            const int32_t expected_scale = int32_t((((scale & 1) ? scale - 1 : scale) >> 1) - 32);
            check(magnitude.range(63, 0).to_uint64() == expected, "sqrt root + sticky", index);
            check(magnitude.range(255, 64) == 0, "sqrt high bits clear", index);
            check(got_scale == expected_scale, "sqrt scale", index);
        } else {
            const unsigned __int128 dividend = (unsigned __int128)a << 64;
            const unsigned __int128 quotient = dividend / b;
            const unsigned __int128 remainder = dividend - quotient * (unsigned __int128)b;
            const unsigned __int128 expected = quotient | (remainder != 0 ? 1 : 0);
            check(magnitude.range(127, 0) == to_u128(expected), "div quotient + sticky", index);
            if (!(magnitude.range(127, 0) == to_u128(expected)))
                std::cerr << "  got=0x" << std::hex << magnitude.range(127, 64).to_uint64() << "_"
                          << magnitude.range(63, 0).to_uint64() << " expected=0x"
                          << uint64_t(expected >> 64) << "_" << uint64_t(expected) << std::dec
                          << " quotient=0x" << std::hex << uint64_t(quotient >> 64) << "_"
                          << uint64_t(quotient) << " remainder=" << uint64_t(remainder) << '\n';
            check(magnitude.range(255, 128) == 0, "div high bits clear", index);
            check(got_scale == int32_t(scale - 64), "div scale", index);
        }

        for (int i = 0; i < 3; ++i) {
            step();
            check(resp_valid.read() && busy.read(), "response held under backpressure", index);
            check(resp_magnitude.read() == magnitude, "response stable", index);
        }
        resp_ready.write(true);
        settle();
        step();
        check(!busy.read() && req_ready.read() && !resp_valid.read(), "return to idle", index);
        resp_ready.write(false);
        settle();
    }

    void stimulus() {
        rstn.write(false);
        req_valid.write(false);
        req_sqrt.write(false);
        req_sign.write(false);
        req_a.write(0);
        req_b.write(0);
        req_scale.write(0);
        resp_ready.write(false);
        wait(clk.negedge_event());
        step();
        rstn.write(true);
        settle();

        unsigned index = 0;
        run(false, false, 0x10000000000000ull, 0x10000000000000ull, 0, index++);
        run(false, true, 0x1fffffffffffffull, 0x10000000000000ull, -63, index++);
        run(true, false, 0x10000000000000ull, 0, 0, index++);
        run(true, false, 0x10000000000000ull, 0, 1, index++);
        run(true, true, 0x1fffffffffffffull, 0, 1, index++);

        std::mt19937_64 rng(20240911);
        for (int i = 0; i < 120; ++i) {
            const uint64_t a = significand(rng);
            const uint64_t b = significand(rng);
            const int scale = int(rng() % 401) - 200;
            run(false, (rng() & 1) != 0, a, b, scale, index++);
            run(true, (rng() & 1) != 0, a, 0, scale, index++);
        }
        // Significand-range extremes, including the exact-power-of-two cases.
        run(false, false, 0x1fffffffffffffull, 0x1fffffffffffffull, 0, index++);
        run(false, false, 0x1fffffffffffffull, 0x10000000000000ull, 0, index++);
        run(false, false, 0x10000000000000ull, 0x1fffffffffffffull, 0, index++);
        run(true, false, 0x1fffffffffffffull, 0, 0, index++);
        run(true, false, 0x10000000000000ull, 0, -127, index++);

        std::cout << "FDU: " << index << " divide/sqrt transactions: 64-step latency, "
                     "handshake, backpressure\n"
                     "     and independent 128-bit reference values PASS\n";
        sc_core::sc_stop();
    }
};

int sc_main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    sc_core::sc_set_time_resolution(1, sc_core::SC_NS);
    FPDivSqrt_TB tb("tb");
    sc_core::sc_start();
    return 0;
}
