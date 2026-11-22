#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <defhelper.hpp>
#include <run.hpp>

#include "../header.hpp"

TOP("../FPU.hpp");
PROJECT("..");

REQUEST(s1input, handshake=1,
    ARG(uint32_t) inst,
    ARG(uint64_t) rs1,
    ARG(uint64_t) rs2,
    ARG(uint64_t) rs3,
    ARG(uint8_t) frm);
REQUEST(sNoutput, handshake=1, RESP(uint64_t) result, RESP(uint8_t) fflags);

GLOBAL() {
    uint64_t test_cycle = 0;
    uint32_t test_count = 0;
    uint32_t iterative_count = 0;
    uint32_t maximum_latency = 0;
}

SIMULATION() {
    auto opfp = [](uint8_t funct7, uint8_t rs2_field, uint8_t funct3) {
        return (static_cast<uint32_t>(funct7) << 25) |
               (static_cast<uint32_t>(rs2_field) << 20) |
               (static_cast<uint32_t>(funct3) << 12) | 0x53U;
    };
    auto fused = [](uint8_t opcode, bool is_double, uint8_t rm) {
        return (static_cast<uint32_t>(is_double ? 1U : 0U) << 25) |
               (static_cast<uint32_t>(rm) << 12) | opcode;
    };
    auto dbits = [](double value) {
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    };
    auto fbits = [](float value) {
        uint32_t low = 0;
        std::memcpy(&low, &value, sizeof(low));
        return 0xffffffff00000000ULL | low;
    };
    auto dfrom = [](uint64_t bits) {
        double value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    auto ffrom = [](uint32_t bits) {
        float value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    auto canonicalize = [](uint64_t bits, bool is_double) {
        if (is_double) {
            uint64_t exp = bits & 0x7ff0000000000000ULL;
            uint64_t frac = bits & 0x000fffffffffffffULL;
            return (exp == 0x7ff0000000000000ULL && frac != 0ULL) ?
                   0x7ff8000000000000ULL : bits;
        }
        uint32_t low = static_cast<uint32_t>(bits);
        uint32_t exp = low & 0x7f800000U;
        uint32_t frac = low & 0x007fffffU;
        return (exp == 0x7f800000U && frac != 0U) ?
               0xffffffff7fc00000ULL : (bits | 0xffffffff00000000ULL);
    };
    auto host_flags = []() {
        int exceptions = std::fetestexcept(FE_ALL_EXCEPT);
        uint8_t flags = 0;
        if ((exceptions & FE_INEXACT) != 0) flags |= FP_FFLAG_NX;
        if ((exceptions & FE_UNDERFLOW) != 0) flags |= FP_FFLAG_UF;
        if ((exceptions & FE_OVERFLOW) != 0) flags |= FP_FFLAG_OF;
        if ((exceptions & FE_DIVBYZERO) != 0) flags |= FP_FFLAG_DZ;
        if ((exceptions & FE_INVALID) != 0) flags |= FP_FFLAG_NV;
        return flags;
    };

    auto fail = [&](const char *reason, uint32_t inst, uint64_t got, uint64_t expected,
                    uint8_t got_flags, uint8_t expected_flags) {
        std::printf("FPU failed: %s test=%u inst=0x%08x got=0x%016llx expected=0x%016llx "
                    "flags=0x%02x expected_flags=0x%02x cycle=%llu\n",
                    reason, test_count, inst,
                    static_cast<unsigned long long>(got),
                    static_cast<unsigned long long>(expected),
                    got_flags, expected_flags,
                    static_cast<unsigned long long>(test_cycle));
        std::exit(1);
    };

    auto run = [&](uint32_t inst, uint64_t a, uint64_t b, uint64_t c,
                   uint8_t frm, uint64_t expected, uint8_t expected_flags) {
        if (!s1input(inst, a, b, c, frm)) fail("input not ready", inst, 0, expected, 0, expected_flags);
        uint64_t result = 0;
        uint8_t flags = 0;
        if (sNoutput(result, flags)) fail("same-cycle output", inst, result, expected, flags, expected_flags);
        uint32_t elapsed = 0;
        bool completed = false;
        while (!completed && elapsed < 128U) {
            sim_nextcycle();
            ++test_cycle;
            ++elapsed;
            completed = sNoutput(result, flags);
            if (!completed && s1input(inst, ~a, ~b, ~c, frm))
                fail("accepted while busy", inst, result, expected, flags, expected_flags);
        }
        if (!completed) fail("output timeout", inst, result, expected, flags, expected_flags);
        uint8_t opcode = static_cast<uint8_t>(inst & 0x7fU);
        uint8_t operation = static_cast<uint8_t>((inst >> 27) & 0x1fU);
        bool iterative = opcode == 0x53U && (operation == 0x03U || operation == 0x0bU);
        if (iterative) {
            ++iterative_count;
            if (elapsed > maximum_latency) maximum_latency = elapsed;
        }
        // Per-class response latency of the timing-accurate datapath:
        // misc 20, f2i/op8/op26 21, i2f(op24) 26, add/sub 21/31,
        // mul 21/86, fused 21/98, div/sqrt 22 immediate / 87 iterative.
        uint32_t minimum_latency = 20U;
        uint32_t expected_latency = 20U;
        if (iterative) {
            minimum_latency = 22U;
            expected_latency = 87U;
        } else if (opcode == 0x43U || opcode == 0x47U || opcode == 0x4bU || opcode == 0x4fU) {
            minimum_latency = 21U;
            expected_latency = 98U;
        } else if (operation == 0x00U || operation == 0x01U) {
            minimum_latency = 21U;
            expected_latency = 31U;
        } else if (operation == 0x02U) {
            minimum_latency = 21U;
            expected_latency = 86U;
        } else if (operation == 0x18U) {
            minimum_latency = 26U;
            expected_latency = 26U;
        } else if (operation == 0x08U || operation == 0x1aU) {
            minimum_latency = 21U;
            expected_latency = 21U;
        }
        if (elapsed < minimum_latency || elapsed > expected_latency) {
            fail("class latency", inst, elapsed, expected_latency, flags, expected_flags);
        }
        if (result != expected) fail("result", inst, result, expected, flags, expected_flags);
        if (flags != expected_flags) fail("fflags", inst, result, expected, flags, expected_flags);
        // Optional transaction trace consumed by the handwritten SV regression.
        if (std::getenv("FPU_VECTORS"))
            std::printf("VECTOR %x %llx %llx %llx %x %llx %x %x\n",
                inst, static_cast<unsigned long long>(a), static_cast<unsigned long long>(b),
                static_cast<unsigned long long>(c), frm,
                static_cast<unsigned long long>(result), flags, elapsed);
        if (s1input(inst, a, b, c, frm)) fail("accepted in output cycle", inst, result, expected, flags, expected_flags);
        sim_nextcycle();
        ++test_cycle;
        ++test_count;
    };

    sim_reset();

    // Basic arithmetic and all four fused opcodes, in both formats.
    run(opfp(0x01, 0, FP_RM_RNE), dbits(1.0), dbits(2.0), 0, 0, dbits(3.0), 0);
    run(opfp(0x05, 0, FP_RM_RNE), dbits(5.0), dbits(2.0), 0, 0, dbits(3.0), 0);
    run(opfp(0x09, 0, FP_RM_RNE), dbits(3.0), dbits(4.0), 0, 0, dbits(12.0), 0);
    run(opfp(0x0d, 0, FP_RM_RNE), dbits(7.0), dbits(2.0), 0, 0, dbits(3.5), 0);
    run(opfp(0x2d, 0, FP_RM_RNE), dbits(4.0), 0, 0, 0, dbits(2.0), 0);
    run(opfp(0x00, 0, FP_RM_RNE), fbits(1.0f), fbits(2.0f), 0, 0, fbits(3.0f), 0);
    run(opfp(0x04, 0, FP_RM_RNE), fbits(5.0f), fbits(2.0f), 0, 0, fbits(3.0f), 0);
    run(opfp(0x08, 0, FP_RM_RNE), fbits(3.0f), fbits(4.0f), 0, 0, fbits(12.0f), 0);
    run(opfp(0x0c, 0, FP_RM_RNE), fbits(7.0f), fbits(2.0f), 0, 0, fbits(3.5f), 0);
    run(opfp(0x2c, 0, FP_RM_RNE), fbits(4.0f), 0, 0, 0, fbits(2.0f), 0);

    constexpr uint8_t fma_opcodes[] = {0x43, 0x47, 0x4b, 0x4f};
    constexpr double fma_expected_d[] = {10.0, 2.0, -2.0, -10.0};
    constexpr float fma_expected_s[] = {10.0f, 2.0f, -2.0f, -10.0f};
    for (uint32_t i = 0; i < 4U; ++i) {
        run(fused(fma_opcodes[i], true, FP_RM_RNE), dbits(2.0), dbits(3.0), dbits(4.0), 0,
            dbits(fma_expected_d[i]), 0);
        run(fused(fma_opcodes[i], false, FP_RM_RNE), fbits(2.0f), fbits(3.0f), fbits(4.0f), 0,
            fbits(fma_expected_s[i]), 0);
    }

    // IEEE-754 special values, canonical NaNs, signed zero, and flags.
    run(opfp(0x01, 0, 0), 0x7ff0000000000000ULL, 0xfff0000000000000ULL, 0, 0,
        0x7ff8000000000000ULL, FP_FFLAG_NV);
    run(opfp(0x09, 0, 0), 0x7ff0000000000000ULL, 0x0000000000000000ULL, 0, 0,
        0x7ff8000000000000ULL, FP_FFLAG_NV);
    run(opfp(0x0d, 0, 0), dbits(1.0), 0, 0, 0,
        0x7ff0000000000000ULL, FP_FFLAG_DZ);
    run(opfp(0x0d, 0, 0), 0, 0, 0, 0,
        0x7ff8000000000000ULL, FP_FFLAG_NV);
    run(opfp(0x2d, 0, 0), dbits(-1.0), 0, 0, 0,
        0x7ff8000000000000ULL, FP_FFLAG_NV);
    run(opfp(0x01, 0, 0), 0x7ff0000000000001ULL, dbits(1.0), 0, 0,
        0x7ff8000000000000ULL, FP_FFLAG_NV);
    run(opfp(0x01, 0, 0), 0x7ff8000000001234ULL, dbits(1.0), 0, 0,
        0x7ff8000000000000ULL, 0);
    run(opfp(0x01, 0, FP_RM_RDN), 0x8000000000000000ULL, 0, 0, 0,
        0x8000000000000000ULL, 0);

    // Directed rounding, overflow and underflow.
    run(opfp(0x01, 0, FP_RM_RNE), dbits(1.0), dbits(0x1p-54), 0, 0,
        dbits(1.0), FP_FFLAG_NX);
    run(opfp(0x01, 0, FP_RM_RUP), dbits(1.0), dbits(0x1p-54), 0, 0,
        0x3ff0000000000001ULL, FP_FFLAG_NX);
    run(opfp(0x09, 0, FP_RM_RNE), 0x7fefffffffffffffULL, dbits(2.0), 0, 0,
        0x7ff0000000000000ULL, FP_FFLAG_OF | FP_FFLAG_NX);
    run(opfp(0x09, 0, FP_RM_RNE), 0x0010000000000000ULL, dbits(0x1p-53), 0, 0,
        0x0000000000000000ULL, FP_FFLAG_UF | FP_FFLAG_NX);
    run(opfp(0x01, 0, FP_RM_DYN), dbits(1.0), dbits(0x1p-54), 0, FP_RM_RUP,
        0x3ff0000000000001ULL, FP_FFLAG_NX);
    run(opfp(0x01, 0, FP_RM_RNE), 0x0000000000000001ULL, 0x0000000000000001ULL, 0, 0,
        0x0000000000000002ULL, 0);
    run(opfp(0x0d, 0, FP_RM_RNE), 0x0010000000000000ULL, dbits(2.0), 0, 0,
        0x0008000000000000ULL, 0);
    run(opfp(0x09, 0, FP_RM_RNE), 0x0000000000000001ULL, dbits(1.0), 0, 0,
        0x0000000000000001ULL, 0);
    run(opfp(0x2d, 0, FP_RM_RNE), 0x0000000000000001ULL, 0, 0, 0,
        0x1e60000000000000ULL, 0);

    double fma_a = 1.0 + 0x1p-27;
    double fma_b = 1.0 - 0x1p-27;
    run(fused(0x43, true, FP_RM_RNE), dbits(fma_a), dbits(fma_b), dbits(-1.0), 0,
        dbits(std::fma(fma_a, fma_b, -1.0)), 0);

    // Sign injection and min/max.
    run(opfp(0x11, 0, 0), dbits(1.5), dbits(-2.0), 0, 0, dbits(-1.5), 0);
    run(opfp(0x11, 0, 1), dbits(1.5), dbits(-2.0), 0, 0, dbits(1.5), 0);
    run(opfp(0x11, 0, 2), dbits(-1.5), dbits(-2.0), 0, 0, dbits(1.5), 0);
    run(opfp(0x10, 0, 0), fbits(1.5f), fbits(-2.0f), 0, 0, fbits(-1.5f), 0);
    run(opfp(0x10, 0, 1), fbits(1.5f), fbits(-2.0f), 0, 0, fbits(1.5f), 0);
    run(opfp(0x10, 0, 2), fbits(-1.5f), fbits(-2.0f), 0, 0, fbits(1.5f), 0);
    run(opfp(0x15, 0, 0), 0x8000000000000000ULL, 0, 0, 0, 0x8000000000000000ULL, 0);
    run(opfp(0x15, 0, 1), 0x8000000000000000ULL, 0, 0, 0, 0, 0);
    run(opfp(0x15, 0, 0), 0x7ff8000000000001ULL, dbits(3.0), 0, 0, dbits(3.0), 0);
    run(opfp(0x14, 0, 0), fbits(-4.0f), fbits(3.0f), 0, 0, fbits(-4.0f), 0);
    run(opfp(0x14, 0, 1), fbits(-4.0f), fbits(3.0f), 0, 0, fbits(3.0f), 0);

    // Comparisons and classification.
    run(opfp(0x51, 0, 2), dbits(2.0), dbits(2.0), 0, 0, 1, 0);
    run(opfp(0x51, 0, 1), dbits(-3.0), dbits(2.0), 0, 0, 1, 0);
    run(opfp(0x51, 0, 0), dbits(2.0), dbits(2.0), 0, 0, 1, 0);
    run(opfp(0x51, 0, 2), 0x7ff8000000000001ULL, dbits(2.0), 0, 0, 0, 0);
    run(opfp(0x51, 0, 1), 0x7ff8000000000001ULL, dbits(2.0), 0, 0, 0, FP_FFLAG_NV);
    run(opfp(0x50, 0, 2), fbits(2.0f), fbits(2.0f), 0, 0, 1, 0);
    run(opfp(0x50, 0, 1), fbits(-3.0f), fbits(2.0f), 0, 0, 1, 0);
    run(opfp(0x50, 0, 0), fbits(2.0f), fbits(2.0f), 0, 0, 1, 0);
    run(opfp(0x71, 0, 1), 0xfff0000000000001ULL, 0, 0, 0, 1ULL << 8, 0);
    run(opfp(0x70, 0, 1), 0xffffffff00000001ULL, 0, 0, 0, 1ULL << 5, 0);
    run(opfp(0x70, 0, 1), 0x000000003f800000ULL, 0, 0, 0, 1ULL << 9, 0);

    // S/D conversion, integer conversion, and bit moves.
    run(opfp(0x20, 1, FP_RM_RNE), dbits(1.5), 0, 0, 0, fbits(1.5f), 0);
    run(opfp(0x21, 0, FP_RM_RNE), fbits(1.5f), 0, 0, 0, dbits(1.5), 0);
    run(opfp(0x20, 1, FP_RM_RNE), 0x7fefffffffffffffULL, 0, 0, 0,
        0xffffffff7f800000ULL, FP_FFLAG_OF | FP_FFLAG_NX);
    run(opfp(0x20, 1, FP_RM_RNE), 0x0000000000000001ULL, 0, 0, 0,
        0xffffffff00000000ULL, FP_FFLAG_UF | FP_FFLAG_NX);
    run(opfp(0x21, 0, FP_RM_RNE), 0xffffffff00000001ULL, 0, 0, 0,
        0x36a0000000000000ULL, 0);
    run(opfp(0x61, 0, FP_RM_RNE), dbits(2.5), 0, 0, 0, 2, FP_FFLAG_NX);
    run(opfp(0x61, 0, FP_RM_RMM), dbits(2.5), 0, 0, 0, 3, FP_FFLAG_NX);
    run(opfp(0x61, 1, FP_RM_RTZ), dbits(-1.0), 0, 0, 0, 0, FP_FFLAG_NV);
    run(opfp(0x61, 2, FP_RM_RNE), dbits(-9.0), 0, 0, 0, static_cast<uint64_t>(-9LL), 0);
    run(opfp(0x61, 3, FP_RM_RNE), dbits(9.0), 0, 0, 0, 9, 0);
    run(opfp(0x61, 2, FP_RM_RNE), 0x7ff8000000000000ULL, 0, 0, 0,
        0x7fffffffffffffffULL, FP_FFLAG_NV);
    run(opfp(0x61, 3, FP_RM_RNE), 0xfff0000000000000ULL, 0, 0, 0,
        0, FP_FFLAG_NV);
    run(opfp(0x60, 0, FP_RM_RTZ), fbits(-2.75f), 0, 0, 0,
        static_cast<uint64_t>(-2LL), FP_FFLAG_NX);
    run(opfp(0x60, 1, FP_RM_RNE), fbits(17.0f), 0, 0, 0, 17, 0);
    run(opfp(0x60, 2, FP_RM_RNE), fbits(-19.0f), 0, 0, 0,
        static_cast<uint64_t>(-19LL), 0);
    run(opfp(0x60, 3, FP_RM_RNE), fbits(23.0f), 0, 0, 0, 23, 0);
    // Integer results larger than the significand: the shift stage has to move
    // the magnitude left, and a magnitude that no longer fits the working width
    // must saturate with NV instead of wrapping.
    run(opfp(0x61, 2, FP_RM_RNE), dbits(1e18), 0, 0, 0, 1000000000000000000ULL, 0);
    run(opfp(0x61, 2, FP_RM_RNE), dbits(9007199254740992.0), 0, 0, 0,
        9007199254740992ULL, 0);
    run(opfp(0x61, 2, FP_RM_RNE), dbits(-1e18), 0, 0, 0,
        static_cast<uint64_t>(-1000000000000000000LL), 0);
    run(opfp(0x61, 0, FP_RM_RNE), dbits(1e18), 0, 0, 0, 0x7fffffffULL, FP_FFLAG_NV);
    run(opfp(0x61, 1, FP_RM_RNE), dbits(-1e18), 0, 0, 0, 0, FP_FFLAG_NV);
    run(opfp(0x61, 3, FP_RM_RNE), dbits(1e18), 0, 0, 0, 1000000000000000000ULL, 0);
    run(opfp(0x61, 2, FP_RM_RNE), 0x5030000000000000ULL, 0, 0, 0,
        0x7fffffffffffffffULL, FP_FFLAG_NV);
    run(opfp(0x61, 2, FP_RM_RNE), dbits(1e300), 0, 0, 0,
        0x7fffffffffffffffULL, FP_FFLAG_NV);
    run(opfp(0x60, 2, FP_RM_RNE), fbits(1.0e9f), 0, 0, 0, 1000000000ULL, 0);
    run(opfp(0x60, 2, FP_RM_RNE), fbits(1.0e30f), 0, 0, 0,
        0x7fffffffffffffffULL, FP_FFLAG_NV);
    run(opfp(0x69, 0, FP_RM_RNE), static_cast<uint64_t>(-7LL), 0, 0, 0, dbits(-7.0), 0);
    run(opfp(0x69, 1, FP_RM_RNE), 0xffffffffULL, 0, 0, 0, dbits(4294967295.0), 0);
    run(opfp(0x69, 2, FP_RM_RNE), static_cast<uint64_t>(-11LL), 0, 0, 0, dbits(-11.0), 0);
    run(opfp(0x69, 3, FP_RM_RNE), ~0ULL, 0, 0, 0, dbits(18446744073709551616.0), FP_FFLAG_NX);
    run(opfp(0x68, 0, FP_RM_RNE), static_cast<uint64_t>(-7LL), 0, 0, 0, fbits(-7.0f), 0);
    run(opfp(0x68, 1, FP_RM_RNE), 0xffffffffULL, 0, 0, 0, fbits(4294967296.0f), FP_FFLAG_NX);
    run(opfp(0x68, 2, FP_RM_RNE), static_cast<uint64_t>(-11LL), 0, 0, 0, fbits(-11.0f), 0);
    run(opfp(0x68, 3, FP_RM_RNE), ~0ULL, 0, 0, 0, fbits(18446744073709551616.0f), FP_FFLAG_NX);
    run(opfp(0x71, 0, 0), 0x0123456789abcdefULL, 0, 0, 0, 0x0123456789abcdefULL, 0);
    run(opfp(0x70, 0, 0), 0xffffffff80000001ULL, 0, 0, 0, 0xffffffff80000001ULL, 0);
    run(opfp(0x79, 0, 0), 0x0123456789abcdefULL, 0, 0, 0, 0x0123456789abcdefULL, 0);
    run(opfp(0x78, 0, 0), 0x0000000080000001ULL, 0, 0, 0, 0xffffffff80000001ULL, 0);

    // Native RNE differential checks for finite arithmetic.
    uint64_t random_state = 0x243f6a8885a308d3ULL;
    auto random64 = [&]() {
        random_state ^= random_state >> 12;
        random_state ^= random_state << 25;
        random_state ^= random_state >> 27;
        return random_state * 0x2545f4914f6cdd1dULL;
    };
    for (uint32_t i = 0; i < 64U; ++i) {
        double da = static_cast<double>(static_cast<int64_t>(random64())) * 0x1p-48;
        double db = static_cast<double>(static_cast<int64_t>(random64())) * 0x1p-48;
        if (db == 0.0) db = 3.0;
        uint64_t abits = dbits(da);
        uint64_t bbits = dbits(db);
        volatile double va = da;
        volatile double vb = db;

        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double add = va + vb;
        run(opfp(0x01, 0, 0), abits, bbits, 0, 0,
            canonicalize(dbits(add), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double mul = va * vb;
        run(opfp(0x09, 0, 0), abits, bbits, 0, 0,
            canonicalize(dbits(mul), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double div = va / vb;
        run(opfp(0x0d, 0, 0), abits, bbits, 0, 0,
            canonicalize(dbits(div), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double sq = std::sqrt(std::fabs(va));
        run(opfp(0x2d, 0, 0), dbits(std::fabs(da)), 0, 0, 0,
            canonicalize(dbits(sq), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double fm = std::fma(va, vb, 1.25);
        run(fused(0x43, true, 0), abits, bbits, dbits(1.25), 0,
            canonicalize(dbits(fm), true), host_flags());
    }

    for (uint32_t i = 0; i < 64U; ++i) {
        float fa = static_cast<float>(static_cast<int32_t>(random64())) * 0x1p-16f;
        float fb = static_cast<float>(static_cast<int32_t>(random64())) * 0x1p-16f;
        if (fb == 0.0f) fb = 3.0f;
        uint64_t abits = fbits(fa);
        uint64_t bbits = fbits(fb);
        volatile float va = fa;
        volatile float vb = fb;

        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float add = va + vb;
        run(opfp(0x00, 0, 0), abits, bbits, 0, 0,
            canonicalize(fbits(add), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float mul = va * vb;
        run(opfp(0x08, 0, 0), abits, bbits, 0, 0,
            canonicalize(fbits(mul), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float div = va / vb;
        run(opfp(0x0c, 0, 0), abits, bbits, 0, 0,
            canonicalize(fbits(div), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float sq = std::sqrt(std::fabs(va));
        run(opfp(0x2c, 0, 0), fbits(std::fabs(fa)), 0, 0, 0,
            canonicalize(fbits(sq), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float fm = std::fma(va, vb, 1.25f);
        run(fused(0x43, false, 0), abits, bbits, fbits(1.25f), 0,
            canonicalize(fbits(fm), false), host_flags());

        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float narrowed = static_cast<float>(static_cast<double>(va));
        run(opfp(0x20, 1, 0), dbits(static_cast<double>(va)), 0, 0, 0,
            canonicalize(fbits(narrowed), false), host_flags());
        run(opfp(0x21, 0, 0), abits, 0, 0, 0, dbits(static_cast<double>(fa)), 0);
    }

    // Random finite bit patterns stress subnormals and the full exponent range.
    for (uint32_t i = 0; i < 64U; ++i) {
        uint64_t abits = random64();
        uint64_t bbits = random64();
        abits = (abits & 0x800fffffffffffffULL) |
                ((random64() % 0x7ffULL) << 52);
        bbits = (bbits & 0x800fffffffffffffULL) |
                ((random64() % 0x7ffULL) << 52);
        if ((bbits & 0x7fffffffffffffffULL) == 0ULL) bbits = dbits(3.0);
        volatile double va = dfrom(abits);
        volatile double vb = dfrom(bbits);

        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double add = va + vb;
        run(opfp(0x01, 0, 0), abits, bbits, 0, 0,
            canonicalize(dbits(add), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double mul = va * vb;
        run(opfp(0x09, 0, 0), abits, bbits, 0, 0,
            canonicalize(dbits(mul), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double div = va / vb;
        run(opfp(0x0d, 0, 0), abits, bbits, 0, 0,
            canonicalize(dbits(div), true), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile double sq = std::sqrt(std::fabs(va));
        run(opfp(0x2d, 0, 0), abits & 0x7fffffffffffffffULL, 0, 0, 0,
            canonicalize(dbits(sq), true), host_flags());
    }

    for (uint32_t i = 0; i < 64U; ++i) {
        uint32_t alow = static_cast<uint32_t>(random64());
        uint32_t blow = static_cast<uint32_t>(random64());
        alow = (alow & 0x807fffffU) | (static_cast<uint32_t>(random64() % 0xffU) << 23);
        blow = (blow & 0x807fffffU) | (static_cast<uint32_t>(random64() % 0xffU) << 23);
        if ((blow & 0x7fffffffU) == 0U) blow = 0x40400000U;
        uint64_t abits = 0xffffffff00000000ULL | alow;
        uint64_t bbits = 0xffffffff00000000ULL | blow;
        volatile float va = ffrom(alow);
        volatile float vb = ffrom(blow);

        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float add = va + vb;
        run(opfp(0x00, 0, 0), abits, bbits, 0, 0,
            canonicalize(fbits(add), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float mul = va * vb;
        run(opfp(0x08, 0, 0), abits, bbits, 0, 0,
            canonicalize(fbits(mul), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float div = va / vb;
        run(opfp(0x0c, 0, 0), abits, bbits, 0, 0,
            canonicalize(fbits(div), false), host_flags());
        std::feclearexcept(FE_ALL_EXCEPT);
        volatile float sq = std::sqrt(std::fabs(va));
        run(opfp(0x2c, 0, 0), 0xffffffff00000000ULL | (alow & 0x7fffffffU), 0, 0, 0,
            canonicalize(fbits(sq), false), host_flags());
    }

    if (maximum_latency <= 2U) {
        std::printf("FPU failed: iterative operations never entered the long-latency path\n");
        std::exit(1);
    }
    std::printf("FPU passed %u directed/differential tests in %llu cycles; "
                "iterative=%u max_latency=%u\n",
                test_count, static_cast<unsigned long long>(test_cycle),
                iterative_count, maximum_latency);
}
