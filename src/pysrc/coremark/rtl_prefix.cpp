// Verilator reference driver for the PyMTL CoreMark speed test.
//
// Runs the handwritten SystemVerilog core (svsrc/core/Core.sv) on the same
// 128 KiB flat image and for the same cycle window as the native PyMTL bench,
// with the same always-ready memory model and MMIO completion handling as
// svsrc/coremark/main.cpp. It prints one JSON line with the observable state so
// the two flows can be compared field for field, and the wall-clock time of the
// cycle window is exactly the simulation speed of the RTL model.
//
//   rtl_prefix <image> <cycles> [wait_cycles]
#include "VCore.h"
#include "verilated.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>

namespace {
constexpr uint64_t MEMORY_BYTES = 128 * 1024;
constexpr uint64_t DONE_ADDR = 0x10000000ULL;
constexpr uint64_t DONE_MAGIC = 0x434f52454d41524bULL;
constexpr uint32_t NOP = 0x00000013u;
}  // namespace

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <image> <cycles> [wait_cycles]\n", argv[0]);
        return 2;
    }
    const uint64_t limit = std::strtoull(argv[2], nullptr, 0);
    const unsigned wait_cycles =
        argc > 3 ? unsigned(std::strtoull(argv[3], nullptr, 0)) : 0u;

    std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
    if (!input) {
        std::fprintf(stderr, "cannot open image: %s\n", argv[1]);
        return 2;
    }
    const std::streamsize size = input.tellg();
    if (size <= 0 || uint64_t(size) > MEMORY_BYTES) {
        std::fprintf(stderr, "image size must be 1..%llu bytes; got %lld\n",
                     (unsigned long long)MEMORY_BYTES, (long long)size);
        return 2;
    }
    std::array<uint32_t, MEMORY_BYTES / 4> imem{};
    std::array<uint8_t, MEMORY_BYTES> dmem{};
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(dmem.data()), size)) {
        std::fprintf(stderr, "failed to read image\n");
        return 2;
    }
    for (size_t i = 0; i < size_t(size); ++i)
        imem[i / 4] |= uint32_t(dmem[i]) << ((i % 4) * 8);
    // The instruction image is zero-padded with NOPs after the loaded bytes,
    // never pre-filled: ORing into a NOP would corrupt every loaded word.
    for (size_t i = (size_t(size) + 3) / 4; i < imem.size(); ++i)
        imem[i] = NOP;

    VCore core;
    core.clk = 0;
    core.rstn = 0;
    core.ifetch_inst = NOP;
    core.dmem_ready = 0;
    core.dmem_rdata = 0;
    core.eval();
    core.clk = 1;
    core.eval();
    core.clk = 0;
    core.eval();
    core.rstn = 1;

    uint64_t cycles = 0, observed_magic = 0;
    unsigned waited = 0;
    bool done = false;
    const auto start = std::chrono::steady_clock::now();
    while (!done && cycles < limit) {
        core.eval();
        core.ifetch_inst =
            core.ifetch_addr < MEMORY_BYTES ? imem[core.ifetch_addr / 4] : NOP;
        core.dmem_ready = 0;
        core.dmem_rdata = 0;
        core.eval();
        if (core.dmem_valid) {
            if ((core.dmem_addr & 7) || core.dmem_addr > MEMORY_BYTES - 8) {
                std::fprintf(stderr, "invalid data address: 0x%016llx\n",
                             (unsigned long long)core.dmem_addr);
                return 1;
            }
            core.dmem_ready = waited >= wait_cycles;
            for (unsigned lane = 0; lane < 8; ++lane)
                core.dmem_rdata |= uint64_t(dmem[core.dmem_addr + lane]) << (8 * lane);
        }
        core.eval();
        if (core.dmem_valid && core.dmem_ready) {
            if (core.dmem_write) {
                if (core.dmem_addr == DONE_ADDR) {
                    observed_magic = core.dmem_wdata;
                    if (core.dmem_wmask != 0xff || observed_magic != DONE_MAGIC) {
                        std::fprintf(stderr, "invalid completion write\n");
                        return 1;
                    }
                    done = true;
                } else {
                    for (unsigned lane = 0; lane < 8; ++lane)
                        if (core.dmem_wmask & (1u << lane))
                            dmem[core.dmem_addr + lane] =
                                uint8_t(core.dmem_wdata >> (8 * lane));
                }
            }
            waited = 0;
        } else if (core.dmem_valid) {
            ++waited;
        }
        core.clk = 1;
        core.eval();
        core.clk = 0;
        core.eval();
        ++cycles;
        if (core.error_pending) {
            std::fprintf(stderr, "core error code=%u pc=0x%016llx\n",
                         unsigned(core.error_code), (unsigned long long)core.error_pc);
            return 1;
        }
    }
    const auto stop = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(stop - start).count();

    std::printf("{\"cycles\":%llu,\"wall_seconds\":%.9f,\"instret\":%llu,"
                "\"fflags\":%u,\"frm\":%u,\"error\":%u,\"error_code\":%u,"
                "\"error_pc\":%llu,\"error_inst\":%u,\"error_value\":%llu,"
                "\"predictions\":%llu,\"mispredictions\":%llu,\"btb_hits\":%llu,"
                "\"magic\":%llu,\"completed\":%u,\"registers\":[",
                (unsigned long long)cycles, seconds,
                (unsigned long long)core.instret_count, unsigned(core.fflags),
                unsigned(core.frm), unsigned(core.error_pending),
                unsigned(core.error_code), (unsigned long long)core.error_pc,
                unsigned(core.error_inst), (unsigned long long)core.error_value,
                (unsigned long long)core.prediction_count,
                (unsigned long long)core.misprediction_count,
                (unsigned long long)core.btb_hit_count,
                (unsigned long long)observed_magic, unsigned(done));
    for (unsigned i = 0; i < 32; ++i)
        std::printf("%s%llu", i ? "," : "", (unsigned long long)core.registers[i]);
    std::printf("],\"float_registers\":[");
    for (unsigned i = 0; i < 32; ++i)
        std::printf("%s%llu", i ? "," : "", (unsigned long long)core.float_registers[i]);
    std::printf("]}\n");
    core.final();
    return 0;
}
