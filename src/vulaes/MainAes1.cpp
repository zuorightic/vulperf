#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <defhelper.hpp>
#include <run.hpp>
#include "header.hpp"

TOP("./aes1.hpp");
PROJECT(".");

REQUEST(encrypt, handshake=1, ARG(Int<128>) data, ARG(Int<128>) key);
QUERY(in_ready, bool);

GLOBAL() {
    Int<128> expected_data[2];
    Int<128> expected_key[2];
    uint32_t accepted_edge[2];
    uint32_t outputs = 0;
    uint32_t edge = 0;
}

SERVICE(ciphertext, ARG(Int<128>) data, ARG(Int<128>) key) {
    if (outputs >= 2U || data != expected_data[outputs] || key != expected_key[outputs]) {
        std::printf("aes1 ciphertext/key mismatch at edge %u\n", edge + 1U);
        std::exit(1);
    }
    if (edge + 1U - accepted_edge[outputs] != 10U) {
        std::printf("aes1 latency mismatch: got %u cycles\n", edge + 1U - accepted_edge[outputs]);
        std::exit(1);
    }
    ++outputs;
}

SIMULATION() {
    Int<128> key0 = Cat(Int<64>(0x0001020304050607ULL), Int<64>(0x08090a0b0c0d0e0fULL));
    Int<128> pt0  = Cat(Int<64>(0x0011223344556677ULL), Int<64>(0x8899aabbccddeeffULL));
    Int<128> ct0  = Cat(Int<64>(0x69c4e0d86a7b0430ULL), Int<64>(0xd8cdb78070b4c55aULL));
    Int<128> key1 = Cat(Int<64>(0x2b7e151628aed2a6ULL), Int<64>(0xabf7158809cf4f3cULL));
    Int<128> pt1  = Cat(Int<64>(0x6bc1bee22e409f96ULL), Int<64>(0xe93d7e117393172aULL));
    Int<128> ct1  = Cat(Int<64>(0x3ad77bb40d7a3660ULL), Int<64>(0xa89ecaf32466ef97ULL));

    sim_reset();
    expected_data[0] = ct0; expected_key[0] = key0; accepted_edge[0] = 1U;
    if (!encrypt(pt0, key0)) std::exit(1);
    for (edge = 0; edge < 10U; ++edge) sim_nextcycle();

    expected_data[1] = ct1; expected_key[1] = key1; accepted_edge[1] = 11U;
    if (!in_ready() || !encrypt(pt1, key1)) std::exit(1);
    for (; edge < 21U; ++edge) sim_nextcycle();
    if (outputs != 2U) std::exit(1);
    std::printf("vulaes aes1 PASS: overlap and 10-cycle latency verified\n");
}
