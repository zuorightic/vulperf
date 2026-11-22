#pragma once

#include <defhelper.hpp>
#include "header.hpp"

// Two registered halves of an AES round.  S1 holds the pre-SubBytes state;
// S2 holds S1's SubBytes/ShiftRows/key-expansion result.  The independently
// stored round counters let two blocks alternate between the two stages.
// Both half-round datapaths work on plain std::array<uint8_t, 16> bytes
// (index 0 = the most significant key/state byte), converted at the wide
// port boundary with from_int128/to_int128, so no dynamically indexed
// pick() survives in TICK_IMPL.

ALIAS_ARRAY1(Packed128, uint8_t, 16);

REGISTER_MUL(s1_round, uint8_t, 2) { s1_round = 0; }
REGISTER_MUL(s1_state, Packed128, 2) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        s1_state[byte] = 0;
    }
}
REGISTER_MUL(s1_key, Packed128, 2) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        s1_key[byte] = 0;
    }
}
REGISTER_MUL(s1_original_key, Packed128, 2) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        s1_original_key[byte] = 0;
    }
}
REGISTER(s2_round, uint8_t) { s2_round = 0; }
REGISTER(s2_state, Packed128) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        s2_state[byte] = 0;
    }
}
REGISTER(s2_key, Packed128) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        s2_key[byte] = 0;
    }
}
REGISTER(s2_original_key, Packed128) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        s2_original_key[byte] = 0;
    }
}

HELPER() {
inline Packed128 from_int128(Int<128> x) {
    Packed128 out;
    out[0] = x.at<127, 120>();
    out[1] = x.at<119, 112>();
    out[2] = x.at<111, 104>();
    out[3] = x.at<103, 96>();
    out[4] = x.at<95, 88>();
    out[5] = x.at<87, 80>();
    out[6] = x.at<79, 72>();
    out[7] = x.at<71, 64>();
    out[8] = x.at<63, 56>();
    out[9] = x.at<55, 48>();
    out[10] = x.at<47, 40>();
    out[11] = x.at<39, 32>();
    out[12] = x.at<31, 24>();
    out[13] = x.at<23, 16>();
    out[14] = x.at<15, 8>();
    out[15] = x.at<7, 0>();
    return out;
}
inline Int<128> to_int128(Packed128 x) {
    return Cat(Int<8>(x[0]),  Int<8>(x[1]),  Int<8>(x[2]),  Int<8>(x[3]),
               Int<8>(x[4]),  Int<8>(x[5]),  Int<8>(x[6]),  Int<8>(x[7]),
               Int<8>(x[8]),  Int<8>(x[9]),  Int<8>(x[10]), Int<8>(x[11]),
               Int<8>(x[12]), Int<8>(x[13]), Int<8>(x[14]), Int<8>(x[15]));
}
inline Packed128 xor_pack128(Packed128 a, Packed128 b) {
    Packed128 out;
    for (uint32_t byte = 0; byte < 16; ++byte) {
        out[byte] = a[byte] ^ b[byte];
    }
    return out;
}

}

REQUEST(ciphertext, ARG(Int<128>) data, ARG(Int<128>) key);

SERVICE(encrypt, handshake=1, ready=(s2_round == 0U || s2_round == 10U),
        ARG(Int<128>) data, ARG(Int<128>) key) {
    // On an empty/final S2 edge this wins over S2's S1 update; when S2 is a
    // non-final round the ready condition prevents a conflicting write.
    // The initial AddRoundKey(K0) is folded into the S1 state load.
    s1_state.setnext<0>(from_int128(data ^ key));
    s1_key.setnext<0>(from_int128(key));
    s1_original_key.setnext<0>(from_int128(key));
    s1_round.setnext<0>(1U);
}

TICK_IMPL() {
    constexpr uint8_t SBOX[256] = {
        0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
        0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
        0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
        0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,0x09,
        0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,
        0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,0xd0,
        0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,
        0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,0xcd,
        0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,0x60,
        0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,0xe0,
        0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,
        0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,0xba,
        0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,
        0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,0xe1,
        0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,0x8c,
        0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
    };
    constexpr uint8_t RCON[] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};

    // Move S1 (SubBytes/ShiftRows + on-the-fly key schedule) into S2 every
    // cycle.  This is independent of the S2->S1 feedback below, allowing two
    // different blocks to advance together.
    if (s1_round != 0U) {
        Packed128 state_cur = s1_state.get();
        Packed128 key_cur = s1_key.get();

        // SubBytes: one flat table lookup per state byte.
        Packed128 sub;
        for (uint32_t byte = 0; byte < 16U; ++byte) {
            sub[byte] = SBOX[state_cur[byte]];
        }

        // ShiftRows: pure byte permutation (column-major, index 0 = the
        // most significant state byte).
        Packed128 shifted;
        shifted[0] = sub[0];
        shifted[1] = sub[5];
        shifted[2] = sub[10];
        shifted[3] = sub[15];
        shifted[4] = sub[4];
        shifted[5] = sub[9];
        shifted[6] = sub[14];
        shifted[7] = sub[3];
        shifted[8] = sub[8];
        shifted[9] = sub[13];
        shifted[10] = sub[2];
        shifted[11] = sub[7];
        shifted[12] = sub[12];
        shifted[13] = sub[1];
        shifted[14] = sub[6];
        shifted[15] = sub[11];

        // On-the-fly key schedule: SubWord(RotWord) ^ Rcon feeding a 2-input
        // XOR chain across the remaining words.
        key_cur[0] ^= static_cast<uint8_t>(SBOX[key_cur[13]] ^ RCON[static_cast<uint32_t>(s1_round) - 1U]);
        key_cur[1] ^= SBOX[key_cur[14]];
        key_cur[2] ^= SBOX[key_cur[15]];
        key_cur[3] ^= SBOX[key_cur[12]];
        for (int i = 4; i < 16; ++i) {
            key_cur[i] ^= key_cur[i - 4];
        }

        s2_state.setnext(shifted);
        s2_key.setnext(key_cur);
        s2_original_key.setnext(s1_original_key.get());
        s2_round.setnext(s1_round);
    } else {
        s2_round.setnext(0U);
    }

    if (s2_round == 10U) {
        // S2 already holds the final-round ShiftRows result and the last
        // round key: emit the one-cycle ciphertext pulse.
        ciphertext(to_int128(xor_pack128(s2_state.get(), s2_key.get())),
                   to_int128(s2_original_key.get()));
    }

    auto mul2 = [](uint8_t x) -> uint8_t {
        if (x & 0x80) {
            return static_cast<uint8_t>(((x << 1) ^ 0x1b) & 0xff);
        } else {
            return static_cast<uint8_t>((x << 1) & 0xff);
        }
    };

    if (s2_round != 0U && s2_round != 10U) {
        // MixColumns: flat XOR-tree form, one shared mul2 per coefficient
        // (indices i..i+3 are the bytes of one state column, i the most
        // significant).
        Packed128 s2_state_cur = s2_state.get();
        Packed128 mixed;
        for (uint32_t i = 0; i < 16; i += 4) {
            uint8_t t = static_cast<uint8_t>(s2_state_cur[i] ^ s2_state_cur[i + 1] ^
                                             s2_state_cur[i + 2] ^ s2_state_cur[i + 3]);
            mixed[i]     = static_cast<uint8_t>(mul2(static_cast<uint8_t>(s2_state_cur[i] ^ s2_state_cur[i + 1])) ^ s2_state_cur[i] ^ t);
            mixed[i + 1] = static_cast<uint8_t>(mul2(static_cast<uint8_t>(s2_state_cur[i + 1] ^ s2_state_cur[i + 2])) ^ s2_state_cur[i + 1] ^ t);
            mixed[i + 2] = static_cast<uint8_t>(mul2(static_cast<uint8_t>(s2_state_cur[i + 2] ^ s2_state_cur[i + 3])) ^ s2_state_cur[i + 2] ^ t);
            mixed[i + 3] = static_cast<uint8_t>(mul2(static_cast<uint8_t>(s2_state_cur[i + 3] ^ s2_state_cur[i])) ^ s2_state_cur[i + 3] ^ t);
        }
        s1_state.setnext<1>(xor_pack128(mixed, s2_key.get()));
        s1_key.setnext<1>(s2_key.get());
        s1_original_key.setnext<1>(s2_original_key.get());
        s1_round.setnext<1>(static_cast<uint8_t>(s2_round + 1U));
    } else {
        s1_round.setnext<1>(0U);
    }
}

QUERY(in_ready, bool) {
    return s2_round == 0U || s2_round == 10U;
}
