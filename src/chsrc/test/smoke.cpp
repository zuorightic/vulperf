#include "VSmoke.h"
#include "verilated.h"
#include <cstdint>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    VSmoke dut;
    uint64_t sum = 0, rng = 0x123456789abcdef0ULL;
    uint32_t count = 0;
    auto random = [&]() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; };
    try {
        for (unsigned cycle = 0; cycle < 1024; ++cycle) {
            dut.clock = 0;
            dut.reset = cycle == 0 || cycle == 513;
            dut.io_enable = cycle % 4 != 0;
            dut.io_a = cycle == 1 ? UINT64_MAX : random();
            dut.io_b = cycle == 1 ? 1 : random();
            dut.eval();
            if (cycle && (dut.io_sum != sum || dut.io_accepted != count))
                throw std::runtime_error("output changed before rising edge");
            if (dut.reset) { sum = 0; count = 0; }
            else if (dut.io_enable) { sum = dut.io_a + dut.io_b; ++count; }
            dut.clock = 1;
            dut.eval();
            if (dut.io_sum != sum || dut.io_accepted != count ||
                bool(dut.io_valid) != (!dut.reset && dut.io_enable))
                throw std::runtime_error("registered result/enable/reset mismatch");
        }
        dut.final();
        std::cout << "Chisel generated RTL: 1024 cycles PASS (reset, hold, latency, overflow)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
