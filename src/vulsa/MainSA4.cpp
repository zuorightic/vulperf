#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>
#include "header.hpp"

TOP("./SA4.hpp");
PROJECT(".");

REQUEST(in_left, ARG(Op4) op, ARG(Data4) data);
REQUEST(in_top, ARG(Valid4) valid, ARG(Data4) data);
SERVICE(out_right, array=4, ARG(Int<2>) op, ARG(Int<8>) data) {
    (void)op;
    (void)data;
}
SERVICE(out_down, array=4, ARG(bool) valid, ARG(Int<8>) data) {
    (void)valid;
    (void)data;
}
SERVICE(out_result, ARG(OutValid4) valid, ARG(OutData4) data) {
    for (uint32_t j = 0; j < 4U; ++j) {
        if (valid[j]) {
            if (got_count[j] >= 8U) {
                std::printf("vulsa SA4 column %u overflow of recorded results\n", j);
                std::exit(1);
            }
            got_data[j][got_count[j]] = data[j];
            ++got_count[j];
        }
    }
}
QUERY(acc_grid, AccGrid);

GLOBAL() {
    uint32_t got_count[4] = {0U, 0U, 0U, 0U};
    Int<16> got_data[4][8];
}

SIMULATION() {
    static const uint8_t A[2][4][4] = {
        {{1, 2, 3, 4},
         {5, 6, 7, 8},
         {9, 10, 11, 12},
         {13, 14, 15, 16}},
        {{2, 0, 1, 3},
         {4, 2, 0, 1},
         {1, 3, 2, 0},
         {0, 1, 3, 2}}};
    static const uint8_t B[2][4][4] = {
        {{16, 15, 14, 13},
         {12, 11, 10, 9},
         {8, 7, 6, 5},
         {4, 3, 2, 1}},
        {{3, 1, 0, 2},
         {1, 0, 2, 3},
         {0, 2, 3, 1},
         {2, 3, 1, 0}}};
    constexpr uint32_t ROUNDS = 2;

    sim_reset();

    // Systolic skew with back-to-back rounds: element e of round r for row
    // i / column i enters at cycle i+4r+e.  Left lanes carry opcodes:
    // e==0 first (overwrite), e==3 last (output next cycle), else accum.
    // The final last-MAC commits at cycle 14 and its pulse appears at
    // cycle 15, so 11 feed cycles plus 5 drain cycles suffice.
    for (uint32_t t = 0; t < 4U * ROUNDS + 3U; ++t) {
        Op4 lo {};
        Valid4 tv {};
        Data4 dl {};
        Data4 dt {};
        for (uint32_t i = 0; i < 4U; ++i) {
            int32_t k = static_cast<int32_t>(t) - static_cast<int32_t>(i);
            if (k >= 0 && k < static_cast<int32_t>(4U * ROUNDS)) {
                uint32_t kk = static_cast<uint32_t>(k);
                uint32_t r = kk / 4U;
                uint32_t e = kk % 4U;
                uint32_t op = (e == 0U) ? 2U : ((e == 3U) ? 3U : 1U);
                lo[i] = Int<2>(op);
                dl[i] = Int<8>(A[r][i][e]);
                tv[i] = true;
                dt[i] = Int<8>(B[r][e][i]);
            }
        }
        in_left(lo, dl);
        in_top(tv, dt);
        sim_nextcycle();
    }
    for (uint32_t t = 0; t < 5U; ++t) {
        sim_nextcycle();
    }

    // Each column must have pulsed exactly 4 rows x ROUNDS times, in row
    // order within each round, with the correct dot products.
    for (uint32_t j = 0; j < 4U; ++j) {
        if (got_count[j] != 4U * ROUNDS) {
            std::printf("vulsa SA4 column %u: got %u results, expected %u\n",
                        j, got_count[j], 4U * ROUNDS);
            std::exit(1);
        }
        for (uint32_t r = 0; r < ROUNDS; ++r) {
            for (uint32_t i = 0; i < 4U; ++i) {
                uint32_t expect = 0;
                for (uint32_t e = 0; e < 4U; ++e) {
                    expect += static_cast<uint32_t>(A[r][i][e]) * static_cast<uint32_t>(B[r][e][j]);
                }
                uint32_t got = got_data[j][4U * r + i].to<uint32_t>();
                if (got != expect) {
                    std::printf("vulsa SA4 round %u (%u,%u): got %u expected %u\n",
                                r, i, j, got, expect);
                    std::exit(1);
                }
            }
        }
    }

    // After round 1 completes, every first-marker overwrite must have left
    // exactly the round-1 results in the accumulators.
    AccGrid grid = acc_grid();
    for (uint32_t i = 0; i < 4U; ++i) {
        for (uint32_t j = 0; j < 4U; ++j) {
            uint32_t expect = 0;
            for (uint32_t e = 0; e < 4U; ++e) {
                expect += static_cast<uint32_t>(A[1][i][e]) * static_cast<uint32_t>(B[1][e][j]);
            }
            if (grid[i][j].to<uint32_t>() != expect) {
                std::printf("vulsa SA4 final acc (%u,%u): got %u expected %u\n",
                            i, j, grid[i][j].to<uint32_t>(), expect);
                std::exit(1);
            }
        }
    }
    std::printf("vulsa SA4 PASS: 2 back-to-back rounds, per-column out_result stream and acc_grid verified\n");
}
