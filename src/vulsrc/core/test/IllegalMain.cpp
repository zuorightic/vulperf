#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>

#include "../header.hpp"

TOP("../Core.hpp");
PROJECT("..");

GLOBAL() {
    std::array<uint32_t, 16> instruction_memory{};
}

SERVICE(ifetch, ARG(uint64_t) addr, RESP(uint32_t) inst) {
    inst = instruction_memory[static_cast<size_t>(addr >> 2) & 15U];
}

SERVICE(dmem,
    handshake=1,
    ready=true,
    ARG(uint64_t) addr,
    ARG(bool) write,
    ARG(uint64_t) wdata,
    ARG(uint8_t) wmask,
    RESP(uint64_t) rdata) {
    (void)addr;
    (void)write;
    (void)wdata;
    (void)wmask;
    rdata = 0;
}

QUERY(status, CoreStatus);

SIMULATION() {
    for (auto &word : instruction_memory) word = 0x00000013U;
    instruction_memory[0] = 0xffffffffU;

    sim_reset();
    for (uint32_t cycle = 0; cycle < 8U; ++cycle) {
        CoreStatus s = status();
        if (s.error_pending) {
            if (s.error_code != CORE_ERR_ILLEGAL_INSTRUCTION ||
                s.error_pc != 0ULL || s.error_inst != 0xffffffffU ||
                s.error_value != 0xffffffffULL) {
                std::printf("incorrect illegal-instruction context\n");
                std::exit(1);
            }
            std::printf("illegal instruction reached WB with complete error context\n");
            return;
        }
        sim_nextcycle();
    }

    std::printf("illegal instruction did not reach WB\n");
    std::exit(1);
}

