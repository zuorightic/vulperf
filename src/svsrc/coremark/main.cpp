#include "VCore.h"
#include "verilated.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>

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
    core.clk = 0;
    core.rstn = 0;
    core.ifetch_inst = 0x13;
    core.dmem_ready = 0;
    core.dmem_rdata = 0;
    core.eval();
    core.clk = 1;
    core.eval();
    core.clk = 0;
    core.eval();
    core.rstn = 1;

    uint64_t cycles = 0, observed_magic = 0;
    bool done = false;
    const auto start = std::chrono::steady_clock::now();
    while (!done && cycles < MAX_CYCLES && !Verilated::gotFinish()) {
        core.eval();
        if (core.ifetch_valid && ((core.ifetch_addr & 3) || core.ifetch_addr >= MEMORY_BYTES)) {
            std::fprintf(stderr, "invalid instruction fetch address: 0x%016llx\n", (unsigned long long)core.ifetch_addr);
            return 1;
        }
        core.ifetch_inst = core.ifetch_addr < MEMORY_BYTES ? imem[core.ifetch_addr / 4] : 0x13;
        core.dmem_ready = 1;
        core.dmem_rdata = 0;
        core.eval();
        if (core.dmem_valid && core.dmem_addr != DONE_ADDR) {
            if ((core.dmem_addr & 7) || core.dmem_addr > MEMORY_BYTES - 8) {
                std::fprintf(stderr, "invalid data address: 0x%016llx\n", (unsigned long long)core.dmem_addr);
                return 1;
            }
            for (unsigned lane = 0; lane < 8; ++lane)
                core.dmem_rdata |= uint64_t(dmem[core.dmem_addr + lane]) << (lane * 8);
        }
        core.eval();
        // Commit each accepted store exactly once at the accepting clock edge.
        if (core.dmem_valid && core.dmem_ready && core.dmem_write) {
            if (core.dmem_addr == DONE_ADDR) {
                observed_magic = core.dmem_wdata;
                if (core.dmem_wmask != 0xff || observed_magic != DONE_MAGIC) {
                    std::fprintf(stderr, "invalid CoreMark completion write: wmask=0x%02x wdata=0x%016llx\n",
                                 unsigned(core.dmem_wmask), (unsigned long long)observed_magic);
                    return 1;
                }
                done = true;
            } else {
                for (unsigned lane = 0; lane < 8; ++lane)
                    if (core.dmem_wmask & (1u << lane))
                        dmem[core.dmem_addr + lane] = uint8_t(core.dmem_wdata >> (lane * 8));
            }
        }
        core.clk = 1;
        core.eval();
        core.clk = 0;
        core.eval();
        ++cycles;
        if (core.error_pending) {
            std::fprintf(stderr, "Core error: code=%u pc=0x%016llx inst=0x%08x value=0x%016llx cycles=%llu\n",
                         unsigned(core.error_code), (unsigned long long)core.error_pc, unsigned(core.error_inst),
                         (unsigned long long)core.error_value, (unsigned long long)cycles);
            return 1;
        }
    }
    const auto stop = std::chrono::steady_clock::now();
    if (!done) {
        std::fprintf(stderr, "CoreMark did not complete: cycles=%llu pc=0x%016llx\n",
                     (unsigned long long)cycles, (unsigned long long)core.next_fetch_pc);
        return 1;
    }
    if (core.cycle_count != cycles) {
        std::fprintf(stderr, "cycle accounting mismatch: local=%llu core=%llu\n",
                     (unsigned long long)cycles, (unsigned long long)core.cycle_count);
        return 1;
    }
    const double seconds = std::chrono::duration<double>(stop - start).count();
    const double cpi = core.instret_count ? double(cycles) / core.instret_count : 0;
    const double accuracy = core.prediction_count ? 1.0 - double(core.misprediction_count) / core.prediction_count : 0;
    std::printf("COREMARK_SIM_RESULT cycles=%llu wall_seconds=%.9f cycles_per_wall_second=%.3f "
                "instret=%llu cpi=%.6f branch_predictions=%llu branch_mispredictions=%llu "
                "btb_hits=%llu branch_accuracy=%.6f magic=0x%016llx\n",
                (unsigned long long)cycles, seconds, seconds > 0 ? cycles / seconds : 0,
                (unsigned long long)core.instret_count, cpi, (unsigned long long)core.prediction_count,
                (unsigned long long)core.misprediction_count, (unsigned long long)core.btb_hit_count,
                accuracy, (unsigned long long)observed_magic);
    core.final();
    return 0;
}
