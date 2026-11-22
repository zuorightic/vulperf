#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>
#include "header.hpp"

TOP("./SA16.hpp");
PROJECT(".");

REQUEST(in_left, ARG(Op16) op, ARG(Data16) data);
REQUEST(in_top, ARG(Valid16) valid, ARG(Data16) data);
SERVICE(out_right, array=16, ARG(Int<2>) op, ARG(Int<8>) data) {
    (void)op;
    (void)data;
}
SERVICE(out_down, array=16, ARG(bool) valid, ARG(Int<8>) data) {
    (void)valid;
    (void)data;
}
SERVICE(out_result, ARG(OutValid16) valid, ARG(OutData16) data) {
    for (uint32_t j = 0; j < 16U; ++j) {
        if (valid[j]) {
            if (got_count[j] >= 16U * 2U) {
                std::printf("vulsa SA16 column %u overflow of recorded results\n", j);
                std::exit(1);
            }
            got_data[j][got_count[j]] = data[j];
            ++got_count[j];
        }
    }
}
QUERY(acc_grid, AccGrid16);

GLOBAL() {
    uint32_t got_count[16] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    Int<16> got_data[16][16 * 2U];
}

SIMULATION() {
    constexpr uint32_t ROUNDS = 2;
    auto a_val = [](uint32_t r, uint32_t i, uint32_t e) {
        return static_cast<uint8_t>((i * 7U + e * 3U + r * 5U) % 17U);
    };
    auto b_val = [](uint32_t r, uint32_t e, uint32_t j) {
        return static_cast<uint8_t>((e * 5U + j * 11U + r * 3U) % 13U);
    };

    sim_reset();

    // Systolic skew with spaced rounds: element e of round r for row i /
    // column i enters at cycle i + r*N + e.  The inter-round period must be
    // at least the mesh dimension N so that, per column, round r+1's first
    // output pulse never collides with round r's last one (at most one PE
    // per column pulses per cycle).  Left lanes carry opcodes: e==0 first
    // (overwrite), e==3 last (output next cycle), else accum.
    const uint32_t feed_cycles = 16U * ROUNDS + 3U;
    for (uint32_t t = 0; t < feed_cycles; ++t) {
        Op16 lo {};
        Valid16 tv {};
        Data16 dl {};
        Data16 dt {};
        for (uint32_t i = 0; i < 16U; ++i) {
            int32_t local = static_cast<int32_t>(t) - static_cast<int32_t>(i);
            if (local >= 0) {
                uint32_t r = static_cast<uint32_t>(local) / 16U;
                uint32_t e = static_cast<uint32_t>(local) % 16U;
                if (r < ROUNDS && e < 4U) {
                    uint32_t op = (e == 0U) ? 2U : ((e == 3U) ? 3U : 1U);
                    lo[i] = Int<2>(op);
                    dl[i] = Int<8>(a_val(r, i, e));
                    tv[i] = true;
                    dt[i] = Int<8>(b_val(r, e, i));
                }
            }
        }
        in_left(lo, dl);
        in_top(tv, dt);
        sim_nextcycle();
    }
    for (uint32_t t = 0; t < 16U + 1U; ++t) {
        sim_nextcycle();
    }

    // Each column must have pulsed exactly 16 rows x ROUNDS times, in row
    // order within each round, with the correct dot products.
    for (uint32_t j = 0; j < 16U; ++j) {
        if (got_count[j] != 16U * ROUNDS) {
            std::printf("vulsa SA16 column %u: got %u results, expected %u\n",
                        j, got_count[j], 16U * ROUNDS);
            std::exit(1);
        }
        for (uint32_t r = 0; r < ROUNDS; ++r) {
            for (uint32_t i = 0; i < 16U; ++i) {
                uint32_t expect = 0;
                for (uint32_t e = 0; e < 4U; ++e) {
                    expect += static_cast<uint32_t>(a_val(r, i, e)) * static_cast<uint32_t>(b_val(r, e, j));
                }
                uint32_t got = got_data[j][16U * r + i].to<uint32_t>();
                if (got != expect) {
                    std::printf("vulsa SA16 round %u (%u,%u): got %u expected %u\n",
                                r, i, j, got, expect);
                    std::exit(1);
                }
            }
        }
    }

    // After the final round completes, every first-marker overwrite must
    // have left exactly the last round's results in the accumulators.
    AccGrid16 grid = acc_grid();
    for (uint32_t i = 0; i < 16U; ++i) {
        for (uint32_t j = 0; j < 16U; ++j) {
            uint32_t expect = 0;
            for (uint32_t e = 0; e < 4U; ++e) {
                expect += static_cast<uint32_t>(a_val(ROUNDS - 1U, i, e)) * static_cast<uint32_t>(b_val(ROUNDS - 1U, e, j));
            }
            if (grid[i][j].to<uint32_t>() != expect) {
                std::printf("vulsa SA16 final acc (%u,%u): got %u expected %u\n",
                            i, j, grid[i][j].to<uint32_t>(), expect);
                std::exit(1);
            }
        }
    }
    std::printf("vulsa SA16 PASS: 16x16x16 Int8->Int16 systolic matmul, %u back-to-back rounds, per-column out_result and acc_grid verified\n", ROUNDS);
}
