#include "VCore.h"
#include "verilated.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>

// Verilator harness for the Chisel-generated Core RTL (chsrc/generated/core).
// Functionally identical to svsrc/coremark/main.cpp: COREMARK_BIN raw image,
// separate instruction/data memories, and completion through the MMIO magic
// store.  Port-name and reset-polarity differences only:
//   clk -> clock, active-low rstn -> active-high reset, ports carry io_ prefix.
constexpr uint64_t MEMORY_BYTES = 128 * 1024;
constexpr uint64_t DONE_ADDR = 0x10000000ULL;
constexpr uint64_t DONE_MAGIC = 0x434f52454d41524bULL;
constexpr uint64_t MAX_CYCLES = 1000000000ULL;

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    const char* path = std::getenv("COREMARK_BIN");
    if (!path || !*path) {
        std::fprintf(stderr, "COREMARK_BIN is required and must name the ten-iteration flat binary\n");
        return 2;
    }
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        std::fprintf(stderr, "cannot open COREMARK_BIN: %s\n", path);
        return 2;
    }
    const std::streamsize size = input.tellg();
    if (size <= 0 || uint64_t(size) > MEMORY_BYTES) {
        std::fprintf(stderr, "COREMARK_BIN size must be in 1..131072 bytes; got %lld\n", (long long)size);
        return 2;
    }
    std::array<uint8_t, MEMORY_BYTES> dmem{};
    std::array<uint32_t, MEMORY_BYTES / 4> imem{};
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(dmem.data()), size)) {
        std::fprintf(stderr, "failed to read COREMARK_BIN: %s\n", path);
        return 2;
    }
    // Match Vul: independent instruction/data images, zeroed data and trailing NOPs.
    for (size_t i = 0; i < size_t(size); ++i)
        imem[i / 4] |= uint32_t(dmem[i]) << ((i % 4) * 8);
    for (size_t i = (size_t(size) + 3) / 4; i < imem.size(); ++i)
        imem[i] = 0x13;

    VCore core;
    core.clock = 0;
    core.reset = 1;
    core.io_ifetch_inst = 0x13;
    core.io_dmem_ready = 0;
    core.io_dmem_rdata = 0;
    core.eval();
    core.clock = 1;
    core.eval();
    core.clock = 0;
    core.eval();
    core.reset = 0;

    uint64_t cycles = 0, observed_magic = 0;
    bool done = false;
    const auto start = std::chrono::steady_clock::now();
    while (!done && cycles < MAX_CYCLES && !Verilated::gotFinish()) {
        core.eval();
        if (core.io_ifetch_valid && ((core.io_ifetch_addr & 3) || core.io_ifetch_addr >= MEMORY_BYTES)) {
            std::fprintf(stderr, "invalid instruction fetch address: 0x%016llx\n", (unsigned long long)core.io_ifetch_addr);
            return 1;
        }
        core.io_ifetch_inst = core.io_ifetch_addr < MEMORY_BYTES ? imem[core.io_ifetch_addr / 4] : 0x13;
        core.io_dmem_ready = 1;
        core.io_dmem_rdata = 0;
        core.eval();
        if (core.io_dmem_valid && core.io_dmem_addr != DONE_ADDR) {
            if ((core.io_dmem_addr & 7) || core.io_dmem_addr > MEMORY_BYTES - 8) {
                std::fprintf(stderr, "invalid data address: 0x%016llx\n", (unsigned long long)core.io_dmem_addr);
                return 1;
            }
            for (unsigned lane = 0; lane < 8; ++lane)
                core.io_dmem_rdata |= uint64_t(dmem[core.io_dmem_addr + lane]) << (lane * 8);
        }
        core.eval();
        // Commit each accepted store exactly once at the accepting clock edge.
        if (core.io_dmem_valid && core.io_dmem_ready && core.io_dmem_write) {
            if (core.io_dmem_addr == DONE_ADDR) {
                observed_magic = core.io_dmem_wdata;
                if (core.io_dmem_wmask != 0xff || observed_magic != DONE_MAGIC) {
                    std::fprintf(stderr, "invalid CoreMark completion write: wmask=0x%02x wdata=0x%016llx\n",
                                 unsigned(core.io_dmem_wmask), (unsigned long long)observed_magic);
                    return 1;
                }
                done = true;
            } else {
                for (unsigned lane = 0; lane < 8; ++lane)
                    if (core.io_dmem_wmask & (1u << lane))
                        dmem[core.io_dmem_addr + lane] = uint8_t(core.io_dmem_wdata >> (lane * 8));
            }
        }
        core.clock = 1;
        core.eval();
        core.clock = 0;
        core.eval();
        ++cycles;
        if (core.io_error_pending) {
            std::fprintf(stderr, "Core error: code=%u pc=0x%016llx inst=0x%08x value=0x%016llx cycles=%llu\n",
                         unsigned(core.io_error_code), (unsigned long long)core.io_error_pc, unsigned(core.io_error_inst),
                         (unsigned long long)core.io_error_value, (unsigned long long)cycles);
            return 1;
        }
    }
    const auto stop = std::chrono::steady_clock::now();
    if (!done) {
        std::fprintf(stderr, "CoreMark did not complete: cycles=%llu pc=0x%016llx\n",
                     (unsigned long long)cycles, (unsigned long long)core.io_next_fetch_pc);
        return 1;
    }
    if (core.io_cycle_count != cycles) {
        std::fprintf(stderr, "cycle accounting mismatch: local=%llu core=%llu\n",
                     (unsigned long long)cycles, (unsigned long long)core.io_cycle_count);
        return 1;
    }
    const double seconds = std::chrono::duration<double>(stop - start).count();
    const double cpi = core.io_instret_count ? double(cycles) / core.io_instret_count : 0;
    const double accuracy = core.io_prediction_count ? 1.0 - double(core.io_misprediction_count) / core.io_prediction_count : 0;
    std::printf("COREMARK_SIM_RESULT cycles=%llu wall_seconds=%.9f cycles_per_wall_second=%.3f "
                "instret=%llu cpi=%.6f branch_predictions=%llu branch_mispredictions=%llu "
                "btb_hits=%llu branch_accuracy=%.6f magic=0x%016llx\n",
                (unsigned long long)cycles, seconds, seconds > 0 ? cycles / seconds : 0,
                (unsigned long long)core.io_instret_count, cpi, (unsigned long long)core.io_prediction_count,
                (unsigned long long)core.io_misprediction_count, (unsigned long long)core.io_btb_hit_count,
                accuracy, (unsigned long long)observed_magic);
    core.final();
    return 0;
}
