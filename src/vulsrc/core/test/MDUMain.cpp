#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>

#include "../header.hpp"

TOP("../MDU.hpp");
PROJECT("..");

REQUEST(s1input, handshake=1,
    ARG(uint8_t) op,
    ARG(bool) word_op,
    ARG(uint64_t) lhs,
    ARG(uint64_t) rhs);
REQUEST(sNoutput, handshake=1, RESP(uint64_t) result);
QUERY(status, CoreMduStatus);

GLOBAL() {
    uint64_t test_cycle = 0;
}

SIMULATION() {
    auto sign_extend_word = [](uint64_t value) {
        uint64_t low = value & 0xffffffffULL;
        return ((low & 0x80000000ULL) != 0ULL) ?
               (low | 0xffffffff00000000ULL) : low;
    };

    auto reference = [&](uint8_t op, bool word_op, uint64_t lhs, uint64_t rhs) -> uint64_t {
        if (word_op) {
            uint32_t a = static_cast<uint32_t>(lhs);
            uint32_t b = static_cast<uint32_t>(rhs);
            uint32_t value = 0;
            if (op == CORE_MDU_MUL) {
                value = static_cast<uint32_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b));
            } else if (op == CORE_MDU_DIV) {
                int32_t sa = static_cast<int32_t>(a);
                int32_t sb = static_cast<int32_t>(b);
                if (b == 0U) value = 0xffffffffU;
                else if (a == 0x80000000U && b == 0xffffffffU) value = a;
                else value = static_cast<uint32_t>(sa / sb);
            } else if (op == CORE_MDU_DIVU) {
                value = (b == 0U) ? 0xffffffffU : (a / b);
            } else if (op == CORE_MDU_REM) {
                int32_t sa = static_cast<int32_t>(a);
                int32_t sb = static_cast<int32_t>(b);
                if (b == 0U) value = a;
                else if (a == 0x80000000U && b == 0xffffffffU) value = 0U;
                else value = static_cast<uint32_t>(sa % sb);
            } else {
                value = (b == 0U) ? a : (a % b);
            }
            return sign_extend_word(value);
        }

        if (op == CORE_MDU_MUL) {
            unsigned __int128 product = static_cast<unsigned __int128>(lhs) * rhs;
            return static_cast<uint64_t>(product);
        }
        if (op == CORE_MDU_MULH) {
            __int128 product = static_cast<__int128>(static_cast<int64_t>(lhs)) *
                               static_cast<__int128>(static_cast<int64_t>(rhs));
            return static_cast<uint64_t>(static_cast<unsigned __int128>(product) >> 64);
        }
        if (op == CORE_MDU_MULHSU) {
            __int128 product = static_cast<__int128>(static_cast<int64_t>(lhs)) *
                               static_cast<__int128>(static_cast<unsigned __int128>(rhs));
            return static_cast<uint64_t>(static_cast<unsigned __int128>(product) >> 64);
        }
        if (op == CORE_MDU_MULHU) {
            unsigned __int128 product = static_cast<unsigned __int128>(lhs) * rhs;
            return static_cast<uint64_t>(product >> 64);
        }
        if (op == CORE_MDU_DIV || op == CORE_MDU_REM) {
            int64_t a = static_cast<int64_t>(lhs);
            int64_t b = static_cast<int64_t>(rhs);
            if (rhs == 0ULL) return (op == CORE_MDU_DIV) ? ~0ULL : lhs;
            if (lhs == 0x8000000000000000ULL && rhs == ~0ULL) {
                return (op == CORE_MDU_DIV) ? lhs : 0ULL;
            }
            return (op == CORE_MDU_DIV) ? static_cast<uint64_t>(a / b) :
                                          static_cast<uint64_t>(a % b);
        }
        if (rhs == 0ULL) return (op == CORE_MDU_DIVU) ? ~0ULL : lhs;
        return (op == CORE_MDU_DIVU) ? (lhs / rhs) : (lhs % rhs);
    };

    auto fail = [&](const char *reason, uint32_t case_id, uint8_t op, bool word_op,
                    uint64_t lhs, uint64_t rhs, uint64_t got, uint64_t expected) {
        std::printf("MDU failed: %s case=%u op=%u word=%u lhs=0x%016llx rhs=0x%016llx "
                    "got=0x%016llx expected=0x%016llx cycle=%llu\n",
                    reason, case_id, op, word_op ? 1U : 0U,
                    static_cast<unsigned long long>(lhs),
                    static_cast<unsigned long long>(rhs),
                    static_cast<unsigned long long>(got),
                    static_cast<unsigned long long>(expected),
                    static_cast<unsigned long long>(test_cycle));
        std::exit(1);
    };

    auto run_case = [&](uint32_t case_id, uint8_t op, bool word_op, uint64_t lhs, uint64_t rhs) {
        uint64_t expected = reference(op, word_op, lhs, rhs);
        if (!s1input(op, word_op, lhs, rhs)) {
            fail("input was not ready", case_id, op, word_op, lhs, rhs, 0, expected);
        }

        uint64_t result = 0;
        if (sNoutput(result)) {
            fail("same-cycle output", case_id, op, word_op, lhs, rhs, result, expected);
        }

        bool multiply = op == CORE_MDU_MUL || op == CORE_MDU_MULH ||
                        op == CORE_MDU_MULHSU || op == CORE_MDU_MULHU;
        uint32_t expected_edges = multiply ? 52U : 68U;
        uint32_t expected_prep_remaining = multiply ? 52U : 63U;
        uint32_t edges = 0;
        do {
            sim_nextcycle();
            ++test_cycle;
            ++edges;
            if (edges == 1U) {
                CoreMduStatus inflight = status();
                if (!inflight.busy || inflight.remaining != expected_prep_remaining) {
                    fail("wrong prep remaining", case_id, op, word_op, lhs, rhs,
                         inflight.remaining, expected_prep_remaining);
                }
            }
        } while (!sNoutput(result));

        if (edges != expected_edges) {
            fail("wrong latency", case_id, op, word_op, lhs, rhs, edges, expected_edges);
        }
        if (result != expected) {
            fail("wrong result", case_id, op, word_op, lhs, rhs, result, expected);
        }
        if (s1input(op, word_op, lhs, rhs)) {
            fail("accepted input in output cycle", case_id, op, word_op, lhs, rhs, result, expected);
        }

        sim_nextcycle();
        ++test_cycle;
        CoreMduStatus idle = status();
        if (idle.busy || idle.remaining != 0U) {
            fail("did not return idle", case_id, op, word_op, lhs, rhs,
                 idle.remaining, 0);
        }
    };

    constexpr uint64_t boundary[] = {
        0ULL, 1ULL, 2ULL, 3ULL, 0x7fffffffULL, 0x80000000ULL,
        0xffffffffULL, 0x100000000ULL, 0x7fffffffffffffffULL,
        0x8000000000000000ULL, 0xfffffffffffffffeULL, ~0ULL
    };
    constexpr uint8_t full_ops[] = {
        CORE_MDU_MUL, CORE_MDU_MULH, CORE_MDU_MULHSU, CORE_MDU_MULHU,
        CORE_MDU_DIV, CORE_MDU_DIVU, CORE_MDU_REM, CORE_MDU_REMU
    };
    constexpr uint8_t word_ops[] = {
        CORE_MDU_MUL, CORE_MDU_DIV, CORE_MDU_DIVU, CORE_MDU_REM, CORE_MDU_REMU
    };

    sim_reset();
    uint32_t case_id = 0;
    for (uint8_t op : full_ops) {
        for (uint64_t lhs : boundary) {
            for (uint64_t rhs : boundary) {
                run_case(case_id++, op, false, lhs, rhs);
            }
        }
    }
    for (uint8_t op : word_ops) {
        for (uint64_t lhs : boundary) {
            for (uint64_t rhs : boundary) {
                run_case(case_id++, op, true, lhs, rhs);
            }
        }
    }

    uint64_t random_state = 0x9e3779b97f4a7c15ULL;
    auto random64 = [&]() {
        random_state ^= random_state >> 12;
        random_state ^= random_state << 25;
        random_state ^= random_state >> 27;
        return random_state * 0x2545f4914f6cdd1dULL;
    };
    for (uint32_t index = 0; index < 256U; ++index) {
        uint8_t op = full_ops[index & 7U];
        run_case(case_id++, op, false, random64(), random64());
        if ((index & 1U) == 0U) {
            uint8_t word_op = word_ops[index % 5U];
            run_case(case_id++, word_op, true, random64(), random64());
        }
    }

    std::printf("MDU passed %u boundary/random cases in %llu cycles\n",
                case_id, static_cast<unsigned long long>(test_cycle));
}
