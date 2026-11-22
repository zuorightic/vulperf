#pragma once

#include <defhelper.hpp>
#include "header.hpp"

// AES-128 reference schedule: one complete round per cycle.  encrypt is a
// valid-ready input transaction; ciphertext is a valid-only output pulse.
// The whole round datapath (S-box, ShiftRows, key schedule, MixColumns) is
// flattened straight-line into TICK_IMPL; only the elementary GF(2^8)
// multiply aes_mul is shared through the header HELPER domain.

ALIAS_ARRAY1(Packed128, uint8_t, 16);

REGISTER_MUL(round, uint8_t, 2) {
    round = 0;
}
REGISTER_MUL(state, Packed128, 2) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        state[byte] = 0;
    }
}
REGISTER_MUL(round_key, Packed128, 2) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        round_key[byte] = 0;
    }
}
REGISTER_MUL(original_key, Packed128, 2) {
    for (uint32_t byte = 0; byte < 16; ++byte) {
        original_key[byte] = 0;
    }
}

HELPER() {
inline Packed128 from_int128(Int<128> x) {
    Packed128 out;
    out[0] = x.at<7, 0>();
    out[1] = x.at<15, 8>();
    out[2] = x.at<23, 16>();
    out[3] = x.at<31, 24>();
    out[4] = x.at<39, 32>();
    out[5] = x.at<47, 40>();
    out[6] = x.at<55, 48>();
    out[7] = x.at<63, 56>();
    out[8] = x.at<71, 64>();
    out[9] = x.at<79, 72>();
    out[10] = x.at<87, 80>();
    out[11] = x.at<95, 88>();
    out[12] = x.at<103, 96>();
    out[13] = x.at<111, 104>();
    out[14] = x.at<119, 112>();
    out[15] = x.at<127, 120>();
    return out;
}
inline Int<128> to_int128(Packed128 x) {
    return Cat(Int<8>(x[15]), Int<8>(x[14]), Int<8>(x[13]), Int<8>(x[12]), Int<8>(x[11]), Int<8>(x[10]), Int<8>(x[9]), Int<8>(x[8]),
               Int<8>(x[7]),  Int<8>(x[6]),  Int<8>(x[5]),  Int<8>(x[4]),  Int<8>(x[3]),  Int<8>(x[2]),  Int<8>(x[1]), Int<8>(x[0]));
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

SERVICE(encrypt, handshake=1, ready=(round == 0U || round == 10U),
        ARG(Int<128>) data, ARG(Int<128>) key) {
    // Port 0 takes priority over Tick's port 1 on the final-round edge,
    // exactly matching aes1.sv's overlap behavior.  The initial
    // AddRoundKey(K0) is folded into the state load.
    state.setnext<0>(from_int128(data ^ key));
    round_key.setnext<0>(from_int128(key));
    original_key.setnext<0>(from_int128(key));
    round.setnext<0>(1U);
}

TICK_IMPL() {
    if (round == 0U) return;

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

    Packed128 state_cur = state.get();
    Packed128 key_cur = round_key.get();

    // SubBytes: one flat table lookup per state byte.
    Packed128 sub;
    for (uint32_t byte = 0; byte < 16U; ++byte) {
        sub[byte] = SBOX[state_cur[byte]];
    }

    // ShiftRows: pure byte permutation (column-major, MSB-first).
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

    uint8_t t0 = SBOX[key_cur[13]] ^ RCON[round - 1];
    uint8_t t1 = SBOX[key_cur[14]];
    uint8_t t2 = SBOX[key_cur[15]];
    uint8_t t3 = SBOX[key_cur[12]];

    key_cur[0] ^= t0;
    key_cur[1] ^= t1;
    key_cur[2] ^= t2;
    key_cur[3] ^= t3;
    
    for (int i = 4; i < 16; i++) {
        key_cur[i] ^= key_cur[i-4];
    }

    if (round == 10U) {
        // Final round: no MixColumns; the result is emitted as a one-cycle
        // request pulse while a new pair can be overlapped via port 0.
        ciphertext(to_int128(xor_pack128(shifted, key_cur)), to_int128(original_key.get()));
        round.setnext<1>(0U);
        return;
    }

    auto mul2 = [](uint8_t x) -> uint8_t {
        if (x & 0x80) {
            return ((x << 1) ^ (0x1b)) & 0xff;
        } else {
            return (x << 1) & 0xff;
        }
    };

    // MixColumns: flat XOR-tree form, one shared aes_mul(x, 2) per
    // coefficient (b0..b3 are the bytes of one state column).
    Packed128 mixed;
    for (uint32_t i = 0; i < 16; i+=4) {
        uint8_t t = shifted[i] ^ shifted[i+1] ^ shifted[i+2] ^ shifted[i+3];
        mixed[i] = mul2(shifted[i]  ^ shifted[i+1]) ^ shifted[i]   ^ t;
        mixed[i+1] = mul2(shifted[i+1] ^ shifted[i+2]) ^ shifted[i+1] ^ t;
        mixed[i+2] = mul2(shifted[i+2] ^ shifted[i+3]) ^ shifted[i+2] ^ t;
        mixed[i+3] = mul2(shifted[i+3] ^ shifted[i]  ) ^ shifted[i+3] ^ t;
    }
    state.setnext<1>(xor_pack128(mixed, key_cur));
    round_key.setnext<1>(key_cur);
    round.setnext<1>(static_cast<uint8_t>(round + 1U));
}

QUERY(in_ready, bool) {
    return round == 0U || round == 10U;
}
