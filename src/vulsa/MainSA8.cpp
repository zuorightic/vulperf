#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>
#include "header.hpp"

TOP("./SA8.hpp");
PROJECT(".");

REQUEST(in_left, ARG(Op8) op, ARG(Data8) data);
REQUEST(in_top, ARG(Valid8) valid, ARG(Data8) data);
SERVICE(out_right, array=8, ARG(Int<2>) op, ARG(Int<8>) data) {
    (void)op;
    (void)data;
}
SERVICE(out_down, array=8, ARG(bool) valid, ARG(Int<8>) data) {
    (void)valid;
    (void)data;
}
SERVICE(out_result, ARG(OutValid8) valid, ARG(OutData8) data) {
    for (uint32_t j = 0; j < 8U; ++j) {
        if (valid[j]) {
            if (got_count[j] >= 8U * 2U) {
                std::printf("vulsa SA8 column %u overflow of recorded results\n", j);
                std::exit(1);
            }
            got_data[j][got_count[j]] = data[j];
            ++got_count[j];
        }
    }
}
QUERY(acc_grid, AccGrid8);

GLOBAL() {
    uint32_t got_count[8] = {0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    Int<16> got_data[8][8 * 2U];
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
    const uint32_t feed_cycles = 8U * ROUNDS + 3U;
    for (uint32_t t = 0; t < feed_cycles; ++t) {
        Op8 lo {};
        Valid8 tv {};
        Data8 dl {};
        Data8 dt {};
        for (uint32_t i = 0; i < 8U; ++i) {
            int32_t local = static_cast<int32_t>(t) - static_cast<int32_t>(i);
            if (local >= 0) {
                uint32_t r = static_cast<uint32_t>(local) / 8U;
                uint32_t e = static_cast<uint32_t>(local) % 8U;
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
    for (uint32_t t = 0; t < 8U + 1U; ++t) {
        sim_nextcycle();
    }

    // Each column must have pulsed exactly 8 rows x ROUNDS times, in row
    // order within each round, with the correct dot products.
    for (uint32_t j = 0; j < 8U; ++j) {
        if (got_count[j] != 8U * ROUNDS) {
            std::printf("vulsa SA8 column %u: got %u results, expected %u\n",
                        j, got_count[j], 8U * ROUNDS);
            std::exit(1);
        }
        for (uint32_t r = 0; r < ROUNDS; ++r) {
            for (uint32_t i = 0; i < 8U; ++i) {
                uint32_t expect = 0;
                for (uint32_t e = 0; e < 4U; ++e) {
                    expect += static_cast<uint32_t>(a_val(r, i, e)) * static_cast<uint32_t>(b_val(r, e, j));
                }
                uint32_t got = got_data[j][8U * r + i].to<uint32_t>();
                if (got != expect) {
                    std::printf("vulsa SA8 round %u (%u,%u): got %u expected %u\n",
                                r, i, j, got, expect);
                    std::exit(1);
                }
            }
        }
    }

    // After the final round completes, every first-marker overwrite must
    // have left exactly the last round's results in the accumulators.
    AccGrid8 grid = acc_grid();
    for (uint32_t i = 0; i < 8U; ++i) {
        for (uint32_t j = 0; j < 8U; ++j) {
            uint32_t expect = 0;
            for (uint32_t e = 0; e < 4U; ++e) {
                expect += static_cast<uint32_t>(a_val(ROUNDS - 1U, i, e)) * static_cast<uint32_t>(b_val(ROUNDS - 1U, e, j));
            }
            if (grid[i][j].to<uint32_t>() != expect) {
                std::printf("vulsa SA8 final acc (%u,%u): got %u expected %u\n",
                            i, j, grid[i][j].to<uint32_t>(), expect);
                std::exit(1);
            }
        }
    }
    std::printf("vulsa SA8 PASS: 8x8x8 Int8->Int16 systolic matmul, %u back-to-back rounds, per-column out_result and acc_grid verified\n", ROUNDS);
}
