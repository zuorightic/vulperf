#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include <defhelper.hpp>
#include <run.hpp>

#include "core/header.hpp"

TOP("./core/CoreDynamic.hpp");
PROJECT("./core");

GLOBAL() {
    static constexpr uint64_t COREMARK_MEMORY_BYTES = 128ULL * 1024ULL;
    static constexpr uint64_t COREMARK_DONE_ADDR = 0x0000000010000000ULL;
    static constexpr uint64_t COREMARK_DONE_MAGIC = 0x434f52454d41524bULL;
    static constexpr uint64_t COREMARK_MAX_CYCLES = 1000000000ULL;

    std::array<uint32_t, COREMARK_MEMORY_BYTES / 4> coremark_instruction_memory{};
    std::array<uint8_t, COREMARK_MEMORY_BYTES> coremark_data_memory{};
    bool coremark_done = false;
    bool coremark_bad_completion = false;
    uint64_t coremark_observed_magic = 0;
    uint8_t coremark_observed_wmask = 0;
}

SERVICE(ifetch, ARG(uint64_t) addr, RESP(uint32_t) inst) {
    if ((addr & 3ULL) != 0ULL || addr >= COREMARK_MEMORY_BYTES) {
        std::fprintf(stderr,
                     "CoreMark instruction fetch is outside the 128 KiB image space: 0x%016llx\n",
                     static_cast<unsigned long long>(addr));
        std::exit(1);
    }
    inst = coremark_instruction_memory[static_cast<size_t>(addr >> 2)];
}

SERVICE(dmem,
    handshake=1,
    ready=true,
    ARG(uint64_t) addr,
    ARG(bool) write,
    ARG(uint64_t) wdata,
    ARG(uint8_t) wmask,
    RESP(uint64_t) rdata) {
    rdata = 0;

    if (addr == COREMARK_DONE_ADDR) {
        if (write) {
            coremark_observed_magic = wdata;
            coremark_observed_wmask = wmask;
            if (wmask == 0xffU && wdata == COREMARK_DONE_MAGIC) {
                coremark_done = true;
            } else {
                coremark_bad_completion = true;
            }
        }
    } else {
        if ((addr & 7ULL) != 0ULL || addr + 7ULL >= COREMARK_MEMORY_BYTES) {
            std::fprintf(stderr,
                         "CoreMark data access is outside the 128 KiB memory: 0x%016llx\n",
                         static_cast<unsigned long long>(addr));
            std::exit(1);
        }

        for (uint32_t lane = 0; lane < 8U; ++lane) {
            rdata |= static_cast<uint64_t>(
                         coremark_data_memory[static_cast<size_t>(addr + lane)])
                     << (lane * 8U);
        }

        if (write) {
            for (uint32_t lane = 0; lane < 8U; ++lane) {
                if ((wmask & static_cast<uint8_t>(1U << lane)) != 0U) {
                    coremark_data_memory[static_cast<size_t>(addr + lane)] =
                        static_cast<uint8_t>((wdata >> (lane * 8U)) & 0xffULL);
                }
            }
        }
    }
}

QUERY(status, CoreStatus);
QUERY(branch_stats, BranchPredictorStats);

SIMULATION() {
    const char *bin_path_env = std::getenv("COREMARK_BIN");
    if (bin_path_env == nullptr || bin_path_env[0] == '\0') {
        std::fprintf(stderr, "COREMARK_BIN is required and must name the ten-iteration flat binary\n");
        std::exit(2);
    }

    std::string bin_path(bin_path_env);
    std::ifstream input(bin_path, std::ios::binary | std::ios::ate);
    if (!input) {
        std::fprintf(stderr, "cannot open COREMARK_BIN: %s\n", bin_path.c_str());
        std::exit(2);
    }
    std::streamsize file_size = input.tellg();
    if (file_size <= 0 || static_cast<uint64_t>(file_size) > COREMARK_MEMORY_BYTES) {
        std::fprintf(stderr,
                     "COREMARK_BIN size must be in the range 1..%llu bytes; got %lld\n",
                     static_cast<unsigned long long>(COREMARK_MEMORY_BYTES),
                     static_cast<long long>(file_size));
        std::exit(2);
    }
    input.seekg(0, std::ios::beg);
    std::vector<uint8_t> image(static_cast<size_t>(file_size));
    if (!input.read(reinterpret_cast<char *>(image.data()), file_size)) {
        std::fprintf(stderr, "failed to read COREMARK_BIN: %s\n", bin_path.c_str());
        std::exit(2);
    }

    coremark_instruction_memory.fill(0);
    coremark_data_memory.fill(0);
    for (size_t offset = 0; offset < image.size(); ++offset) {
        coremark_data_memory[offset] = image[offset];
        coremark_instruction_memory[offset >> 2] |=
            static_cast<uint32_t>(image[offset]) << ((offset & 3U) * 8U);
    }
    size_t first_unloaded_word = (image.size() + 3U) >> 2;
    for (size_t index = first_unloaded_word; index < coremark_instruction_memory.size(); ++index) {
        coremark_instruction_memory[index] = 0x00000013U;
    }

    coremark_done = false;
    coremark_bad_completion = false;
    coremark_observed_magic = 0;
    coremark_observed_wmask = 0;
    sim_reset();

    uint64_t simulated_cycles = 0;
    const auto wall_start = std::chrono::steady_clock::now();
    while (!coremark_done && !coremark_bad_completion && simulated_cycles < COREMARK_MAX_CYCLES) {
        sim_nextcycle();
        ++simulated_cycles;
    }
    const auto wall_stop = std::chrono::steady_clock::now();

    if (coremark_bad_completion) {
        std::fprintf(stderr,
                     "invalid CoreMark completion write: wmask=0x%02x wdata=0x%016llx\n",
                     coremark_observed_wmask,
                     static_cast<unsigned long long>(coremark_observed_magic));
        std::exit(1);
    }
    if (!coremark_done) {
        std::fprintf(stderr,
                     "CoreMark did not complete within %llu simulated cycles\n",
                     static_cast<unsigned long long>(COREMARK_MAX_CYCLES));
        std::exit(1);
    }

    const double wall_seconds =
        std::chrono::duration<double>(wall_stop - wall_start).count();
    const double cycles_per_second =
        wall_seconds > 0.0 ? static_cast<double>(simulated_cycles) / wall_seconds : 0.0;
    CoreStatus final_status = status();
    BranchPredictorStats final_branch_stats = branch_stats();
    if (final_status.cycle_count != simulated_cycles) {
        std::fprintf(stderr,
                     "cycle accounting mismatch: local=%llu core=%llu\n",
                     static_cast<unsigned long long>(simulated_cycles),
                     static_cast<unsigned long long>(final_status.cycle_count));
        std::exit(1);
    }

    const double cpi = final_status.instret_count > 0ULL
                           ? static_cast<double>(simulated_cycles) /
                                 static_cast<double>(final_status.instret_count)
                           : 0.0;
    const double branch_accuracy = final_branch_stats.prediction_count > 0ULL
                                       ? 1.0 - static_cast<double>(final_branch_stats.misprediction_count) /
                                                   static_cast<double>(final_branch_stats.prediction_count)
                                       : 0.0;

    std::printf(
        "COREMARK_SIM_RESULT cycles=%llu wall_seconds=%.9f cycles_per_wall_second=%.3f "
        "instret=%llu cpi=%.6f branch_predictions=%llu branch_mispredictions=%llu "
        "btb_hits=%llu branch_accuracy=%.6f magic=0x%016llx\n",
        static_cast<unsigned long long>(simulated_cycles),
        wall_seconds,
        cycles_per_second,
        static_cast<unsigned long long>(final_status.instret_count),
        cpi,
        static_cast<unsigned long long>(final_branch_stats.prediction_count),
        static_cast<unsigned long long>(final_branch_stats.misprediction_count),
        static_cast<unsigned long long>(final_branch_stats.btb_hit_count),
        branch_accuracy,
        static_cast<unsigned long long>(coremark_observed_magic));
}
