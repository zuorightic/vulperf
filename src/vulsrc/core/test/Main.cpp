#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>

#include "../header.hpp"

TOP("../Core.hpp");
PROJECT("..");

PARAMETER(RESET_PC, 0);

GLOBAL() {
    std::array<uint32_t, 256> instruction_memory{};
    std::array<uint8_t, 1024> data_memory{};
    uint64_t test_cycle = 0;
    bool tohost_seen = false;
    uint64_t tohost_value = 0;
    uint32_t completed_data_accesses = 0;
}

SERVICE(ifetch, ARG(uint64_t) addr, RESP(uint32_t) inst) {
    if ((addr & 3ULL) != 0ULL || (addr >> 2) >= instruction_memory.size()) {
        std::printf("invalid instruction fetch address 0x%016llx\n", static_cast<unsigned long long>(addr));
        std::exit(1);
    }
    inst = instruction_memory[static_cast<size_t>(addr >> 2)];
}

SERVICE(dmem,
    handshake=1,
    ready=((test_cycle % 5ULL) != 2ULL),
    ARG(uint64_t) addr,
    ARG(bool) write,
    ARG(uint64_t) wdata,
    ARG(uint8_t) wmask,
    RESP(uint64_t) rdata) {
    if ((addr & 7ULL) != 0ULL || addr + 7ULL >= data_memory.size()) {
        std::printf("invalid aligned data address 0x%016llx\n", static_cast<unsigned long long>(addr));
        std::exit(1);
    }

    rdata = 0;
    for (uint32_t lane = 0; lane < 8U; ++lane) {
        rdata |= static_cast<uint64_t>(data_memory[static_cast<size_t>(addr + lane)]) << (lane * 8U);
    }

    if (write) {
        for (uint32_t lane = 0; lane < 8U; ++lane) {
            if ((wmask & static_cast<uint8_t>(1U << lane)) != 0U) {
                data_memory[static_cast<size_t>(addr + lane)] =
                    static_cast<uint8_t>((wdata >> (lane * 8U)) & 0xffULL);
            }
        }
        if (addr == 0x100ULL) {
            tohost_seen = true;
            tohost_value = wdata;
        }
    }
    ++completed_data_accesses;
}

QUERY(status, CoreStatus);
QUERY(registers, CoreRegisterFile);
QUERY(branch_stats, BranchPredictorStats);

SIMULATION() {
    auto encode_i = [](int32_t imm, uint32_t rs1, uint32_t funct3, uint32_t rd, uint32_t opcode) {
        return ((static_cast<uint32_t>(imm) & 0xfffU) << 20) |
               ((rs1 & 0x1fU) << 15) | ((funct3 & 7U) << 12) |
               ((rd & 0x1fU) << 7) | (opcode & 0x7fU);
    };
    auto encode_r = [](uint32_t funct7, uint32_t rs2, uint32_t rs1, uint32_t funct3, uint32_t rd, uint32_t opcode) {
        return ((funct7 & 0x7fU) << 25) | ((rs2 & 0x1fU) << 20) |
               ((rs1 & 0x1fU) << 15) | ((funct3 & 7U) << 12) |
               ((rd & 0x1fU) << 7) | (opcode & 0x7fU);
    };
    auto encode_s = [](int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3) {
        uint32_t uimm = static_cast<uint32_t>(imm) & 0xfffU;
        return (((uimm >> 5) & 0x7fU) << 25) | ((rs2 & 0x1fU) << 20) |
               ((rs1 & 0x1fU) << 15) | ((funct3 & 7U) << 12) |
               ((uimm & 0x1fU) << 7) | 0x23U;
    };
    auto encode_b = [](int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3) {
        uint32_t uimm = static_cast<uint32_t>(imm) & 0x1fffU;
        return (((uimm >> 12) & 1U) << 31) | (((uimm >> 5) & 0x3fU) << 25) |
               ((rs2 & 0x1fU) << 20) | ((rs1 & 0x1fU) << 15) |
               ((funct3 & 7U) << 12) | (((uimm >> 1) & 0xfU) << 8) |
               (((uimm >> 11) & 1U) << 7) | 0x63U;
    };
    auto encode_j = [](int32_t imm, uint32_t rd) {
        uint32_t uimm = static_cast<uint32_t>(imm) & 0x1fffffU;
        return (((uimm >> 20) & 1U) << 31) | (((uimm >> 1) & 0x3ffU) << 21) |
               (((uimm >> 11) & 1U) << 20) | (((uimm >> 12) & 0xffU) << 12) |
               ((rd & 0x1fU) << 7) | 0x6fU;
    };

    for (auto &word : instruction_memory) word = 0x00000013U;
    for (auto &byte : data_memory) byte = 0;

    instruction_memory[0] = encode_i(5, 0, 0, 1, 0x13);       // addi x1, x0, 5
    instruction_memory[1] = encode_i(7, 1, 0, 2, 0x13);       // addi x2, x1, 7
    instruction_memory[2] = encode_s(0, 2, 0, 3);             // sd x2, 0(x0)
    instruction_memory[3] = encode_i(0, 0, 3, 3, 0x03);       // ld x3, 0(x0)
    instruction_memory[4] = encode_r(0, 1, 3, 0, 4, 0x33);    // add x4, x3, x1
    instruction_memory[5] = encode_b(8, 0, 4, 0);             // beq x4, x0, +8 (not taken)
    instruction_memory[6] = encode_i(1, 0, 0, 5, 0x13);       // addi x5, x0, 1
    instruction_memory[7] = encode_b(8, 5, 5, 0);             // beq x5, x5, +8
    instruction_memory[8] = 0xffffffffU;                       // flushed illegal instruction
    instruction_memory[9] = encode_i(7, 0, 0, 6, 0x13);       // addi x6, x0, 7
    instruction_memory[10] = encode_r(1, 6, 2, 0, 7, 0x33);   // mul x7, x2, x6
    instruction_memory[11] = encode_r(1, 1, 7, 4, 8, 0x33);   // div x8, x7, x1
    instruction_memory[12] = encode_r(1, 1, 7, 6, 9, 0x33);   // rem x9, x7, x1
    instruction_memory[13] = encode_i(-1, 0, 0, 10, 0x1b);    // addiw x10, x0, -1
    instruction_memory[14] = encode_i(31, 5, 1, 11, 0x1b);    // slliw x11, x5, 31
    instruction_memory[15] = encode_i(-128, 0, 0, 13, 0x13);  // addi x13, x0, -128
    instruction_memory[16] = encode_s(3, 13, 0, 0);           // sb x13, 3(x0)
    instruction_memory[17] = encode_i(3, 0, 0, 14, 0x03);     // lb x14, 3(x0)
    instruction_memory[18] = encode_i(3, 0, 4, 15, 0x03);     // lbu x15, 3(x0)
    instruction_memory[19] = encode_j(8, 16);                 // jal x16, +8
    instruction_memory[20] = 0xffffffffU;                      // flushed illegal instruction
    instruction_memory[21] = encode_r(0, 9, 8, 0, 17, 0x33);  // add x17, x8, x9
    instruction_memory[22] = encode_r(1, 0, 7, 4, 18, 0x33);  // div x18, x7, x0
    instruction_memory[23] = encode_r(1, 0, 7, 6, 19, 0x33);  // rem x19, x7, x0
    instruction_memory[24] = encode_i(1, 0, 0, 20, 0x1b);     // addiw x20, x0, 1
    instruction_memory[25] = encode_i(31, 20, 1, 20, 0x1b);   // slliw x20, x20, 31
    instruction_memory[26] = encode_i(-1, 0, 0, 21, 0x13);    // addi x21, x0, -1
    instruction_memory[27] = encode_r(1, 21, 20, 4, 22, 0x3b);// divw x22, x20, x21
    instruction_memory[28] = encode_r(1, 21, 20, 6, 23, 0x3b);// remw x23, x20, x21
    instruction_memory[29] = encode_r(1, 0, 20, 5, 24, 0x3b); // divuw x24, x20, x0
    instruction_memory[30] = encode_r(1, 0, 20, 7, 25, 0x3b); // remuw x25, x20, x0
    // Nested loop: four outer iterations, each with six inner iterations.
    instruction_memory[31] = encode_i(0, 0, 0, 26, 0x13);     // addi x26, x0, 0
    instruction_memory[32] = encode_i(4, 0, 0, 27, 0x13);     // addi x27, x0, 4
    instruction_memory[33] = encode_i(0, 0, 0, 28, 0x13);     // addi x28, x0, 0
    instruction_memory[34] = encode_i(0, 0, 0, 29, 0x13);     // outer: addi x29, x0, 0
    instruction_memory[35] = encode_i(6, 0, 0, 30, 0x13);     // addi x30, x0, 6
    instruction_memory[36] = encode_i(1, 28, 0, 28, 0x13);    // inner: addi x28, x28, 1
    instruction_memory[37] = encode_i(1, 29, 0, 29, 0x13);    // addi x29, x29, 1
    instruction_memory[38] = encode_b(-8, 30, 29, 4);         // blt x29, x30, inner
    instruction_memory[39] = encode_i(1, 26, 0, 26, 0x13);    // addi x26, x26, 1
    instruction_memory[40] = encode_b(-24, 27, 26, 4);        // blt x26, x27, outer

    // Alternating branch pattern inside a ten-iteration loop.
    instruction_memory[41] = encode_i(0, 0, 0, 29, 0x13);     // addi x29, x0, 0
    instruction_memory[42] = encode_i(10, 0, 0, 30, 0x13);    // addi x30, x0, 10
    instruction_memory[43] = encode_i(0, 0, 0, 31, 0x13);     // addi x31, x0, 0
    instruction_memory[44] = encode_i(1, 29, 7, 27, 0x13);    // pattern: andi x27, x29, 1
    instruction_memory[45] = encode_b(8, 0, 27, 0);           // beq x27, x0, even
    instruction_memory[46] = encode_i(1, 31, 0, 31, 0x13);    // odd: addi x31, x31, 1
    instruction_memory[47] = encode_i(1, 29, 0, 29, 0x13);    // even: addi x29, x29, 1
    instruction_memory[48] = encode_b(-16, 30, 29, 4);        // blt x29, x30, pattern
    instruction_memory[49] = encode_s(0x100, 5, 0, 3);        // sd x5, 0x100(x0)

    sim_reset();
    for (test_cycle = 0; test_cycle < 1000 && !tohost_seen; ++test_cycle) {
        sim_nextcycle();
    }
    sim_nextcycle();

    if (!tohost_seen || tohost_value != 1ULL) {
        std::printf("tohost failure: seen=%u value=0x%016llx\n",
                    tohost_seen ? 1U : 0U,
                    static_cast<unsigned long long>(tohost_value));
        std::exit(1);
    }

    CoreRegisterFile regs = registers();
    auto expect_reg = [&](uint32_t index, uint64_t expected) {
        if (regs[index] != expected) {
            std::printf("x%u mismatch: got=0x%016llx expected=0x%016llx\n",
                        index,
                        static_cast<unsigned long long>(regs[index]),
                        static_cast<unsigned long long>(expected));
            std::exit(1);
        }
    };

    expect_reg(0, 0);
    expect_reg(1, 5);
    expect_reg(2, 12);
    expect_reg(3, 12);
    expect_reg(4, 17);
    expect_reg(5, 1);
    expect_reg(6, 7);
    expect_reg(7, 84);
    expect_reg(8, 16);
    expect_reg(9, 4);
    expect_reg(10, ~0ULL);
    expect_reg(11, 0xffffffff80000000ULL);
    expect_reg(13, 0xffffffffffffff80ULL);
    expect_reg(14, 0xffffffffffffff80ULL);
    expect_reg(15, 0x80ULL);
    expect_reg(16, 80ULL);
    expect_reg(17, 20ULL);
    expect_reg(18, ~0ULL);
    expect_reg(19, 84ULL);
    expect_reg(20, 0xffffffff80000000ULL);
    expect_reg(21, ~0ULL);
    expect_reg(22, 0xffffffff80000000ULL);
    expect_reg(23, 0ULL);
    expect_reg(24, ~0ULL);
    expect_reg(25, 0xffffffff80000000ULL);
    expect_reg(26, 4ULL);
    expect_reg(27, 1ULL);
    expect_reg(28, 24ULL);
    expect_reg(29, 10ULL);
    expect_reg(30, 10ULL);
    expect_reg(31, 5ULL);

    CoreStatus final_status = status();
    if (final_status.instret_count != 169ULL) {
        std::printf("instret mismatch: got=%llu expected=169\n",
                    static_cast<unsigned long long>(final_status.instret_count));
        std::exit(1);
    }
    BranchPredictorStats bp = branch_stats();
    bool dynamic_prediction = bp.btb_hit_count != 0ULL;
    uint64_t expected_cycles = dynamic_prediction ? 463ULL : 503ULL;
    uint64_t expected_hits = dynamic_prediction ? 44ULL : 0ULL;
    uint64_t expected_mispredictions = dynamic_prediction ? 19ULL : 39ULL;
    if (final_status.cycle_count != expected_cycles) {
        std::printf("cycle mismatch: got=%llu expected=%llu\n",
                    static_cast<unsigned long long>(final_status.cycle_count),
                    static_cast<unsigned long long>(expected_cycles));
        std::exit(1);
    }
    if (bp.prediction_count != 51ULL || bp.btb_hit_count != expected_hits ||
        bp.misprediction_count != expected_mispredictions) {
        std::printf("branch stats mismatch: predictions=%llu hits=%llu mispredictions=%llu\n",
                    static_cast<unsigned long long>(bp.prediction_count),
                    static_cast<unsigned long long>(bp.btb_hit_count),
                    static_cast<unsigned long long>(bp.misprediction_count));
        std::exit(1);
    }
    if (completed_data_accesses != 6U) {
        std::printf("data access count mismatch: got=%u expected=6\n", completed_data_accesses);
        std::exit(1);
    }
    if (data_memory[3] != 0x80U) {
        std::printf("byte-lane store mismatch: got=0x%02x expected=0x80\n", data_memory[3]);
        std::exit(1);
    }

    std::printf("rv64im five-stage branch smoke passed: cycles=%llu instret=%llu "
                "predictions=%llu hits=%llu mispredictions=%llu\n",
                static_cast<unsigned long long>(final_status.cycle_count),
                static_cast<unsigned long long>(final_status.instret_count),
                static_cast<unsigned long long>(bp.prediction_count),
                static_cast<unsigned long long>(bp.btb_hit_count),
                static_cast<unsigned long long>(bp.misprediction_count));
}
