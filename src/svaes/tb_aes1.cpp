// ---------------------------------------------------------------------------
// tb_aes1.cpp - Verilator functional testbench for aes1 (AES-128, 10 cyc/blk).
//
// Checks performed on every completed block:
//   * ciphertext equals an independent software AES-128 reference,
//   * out_key echoes the submitted key,
//   * out_valid pulses exactly once, exactly 10 cycles after acceptance,
//   * no spurious out_valid pulses.
//
// Phases:
//   A. FIPS-197 Appendix C.1 + NIST SP800-38A known-answer vectors (gaps).
//   B. Back-to-back streaming: in_valid held high, the DUT must accept a new
//      pair on every final-round edge (1 block / 10 cycles, no bubble).
//   C. Random valid gaps (valid asserted with p = 1/3).
//   D. Mid-stream reset, then a clean random re-run.
// ---------------------------------------------------------------------------

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <random>
#include <queue>
#include <verilated.h>
#include "Vaes1.h"

// ------------------- independent AES-128 software reference ----------------
static const uint8_t SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};
static const uint8_t RCON[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};

static uint8_t xt(uint8_t a) { return (uint8_t)((a << 1) ^ ((a & 0x80) ? 0x1b : 0)); }

static void key_expand_ref(const uint8_t key[16], uint8_t rk[11][16]) {
    std::memcpy(rk[0], key, 16);
    for (int r = 1; r <= 10; r++) {
        uint8_t t[4] = {rk[r-1][13], rk[r-1][14], rk[r-1][15], rk[r-1][12]}; // RotWord
        for (int i = 0; i < 4; i++) t[i] = SBOX[t[i]];
        t[0] ^= RCON[r-1];
        for (int c = 0; c < 4; c++) {
            for (int i = 0; i < 4; i++) {
                rk[r][4*c+i] = (uint8_t)(rk[r-1][4*c+i] ^ t[i]);
                t[i] = rk[r][4*c+i];
            }
        }
    }
}

static void aes128_encrypt_ref(const uint8_t in[16], const uint8_t key[16], uint8_t out[16]) {
    uint8_t rk[11][16];
    key_expand_ref(key, rk);
    uint8_t s[16];
    std::memcpy(s, in, 16);
    auto add_rk = [&](int r) { for (int i = 0; i < 16; i++) s[i] ^= rk[r][i]; };
    auto sub_sh = [&]() {
        for (int i = 0; i < 16; i++) s[i] = SBOX[s[i]];
        uint8_t t[16];
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                t[r + 4*c] = s[r + 4*((c + r) & 3)];
        std::memcpy(s, t, 16);
    };
    auto mix = [&]() {
        for (int c = 0; c < 4; c++) {
            uint8_t a0 = s[4*c], a1 = s[4*c+1], a2 = s[4*c+2], a3 = s[4*c+3];
            s[4*c+0] = (uint8_t)(xt(a0) ^ xt(a1) ^ a1 ^ a2 ^ a3);
            s[4*c+1] = (uint8_t)(a0 ^ xt(a1) ^ xt(a2) ^ a2 ^ a3);
            s[4*c+2] = (uint8_t)(a0 ^ a1 ^ xt(a2) ^ xt(a3) ^ a3);
            s[4*c+3] = (uint8_t)(xt(a0) ^ a0 ^ a1 ^ a2 ^ xt(a3));
        }
    };
    add_rk(0);
    for (int r = 1; r <= 9; r++) { sub_sh(); mix(); add_rk(r); }
    sub_sh();
    add_rk(10);
    std::memcpy(out, s, 16);
}

// ------------------------------ helpers ------------------------------------
struct Block { uint8_t data[16]; uint8_t key[16]; uint64_t accept_cycle; };

static Vaes1 dut;
static std::queue<Block> expq;
static uint64_t cycle = 0;
static uint64_t sent = 0, received = 0, errors = 0;

static void hex128(const uint8_t b[16], char* o) {
    for (int i = 0; i < 16; i++) sprintf(o + 2*i, "%02x", b[i]);
}

// Advance one clock edge; drive `send` before it, check output after it.
static void step(bool send, const uint8_t d[16], const uint8_t k[16]) {
    dut.in_valid = send;
    if (send) {
        // AES bytes are MSB-first; Verilator WData word 0 holds bits [31:0].
        for (int w = 0; w < 4; w++) {
            const uint8_t* db = d + 4*(3-w);
            const uint8_t* kb = k + 4*(3-w);
            dut.in_data[w] = ((uint32_t)db[0] << 24) | ((uint32_t)db[1] << 16)
                           | ((uint32_t)db[2] << 8)  |  (uint32_t)db[3];
            dut.in_key[w]  = ((uint32_t)kb[0] << 24) | ((uint32_t)kb[1] << 16)
                           | ((uint32_t)kb[2] << 8)  |  (uint32_t)kb[3];
        }
    }
    dut.clk = 0; dut.eval();
    const bool accept = send && dut.in_ready;
    dut.clk = 1; dut.eval();
    cycle++;
    if (accept) {
        Block b;
        std::memcpy(b.data, d, 16);
        std::memcpy(b.key, k, 16);
        b.accept_cycle = cycle;
        aes128_encrypt_ref(d, k, b.data);   // expected ciphertext
        expq.push(b);
        sent++;
    }
    if (dut.out_valid) {
        uint8_t got_d[16], got_k[16];
        for (int w = 0; w < 4; w++) {
            got_d[4*(3-w)+0] = (uint8_t)(dut.out_data[w] >> 24);
            got_d[4*(3-w)+1] = (uint8_t)(dut.out_data[w] >> 16);
            got_d[4*(3-w)+2] = (uint8_t)(dut.out_data[w] >> 8);
            got_d[4*(3-w)+3] = (uint8_t)(dut.out_data[w]);
            got_k[4*(3-w)+0] = (uint8_t)(dut.out_key[w] >> 24);
            got_k[4*(3-w)+1] = (uint8_t)(dut.out_key[w] >> 16);
            got_k[4*(3-w)+2] = (uint8_t)(dut.out_key[w] >> 8);
            got_k[4*(3-w)+3] = (uint8_t)(dut.out_key[w]);
        }
        if (expq.empty()) {
            printf("[%llu] ERROR: unexpected out_valid (no pending block)\n",
                   (unsigned long long)cycle);
            errors++;
            return;
        }
        Block e = expq.front(); expq.pop();
        received++;
        if (cycle != e.accept_cycle + 10) {
            char cd[33]; hex128(e.data, cd);
            printf("[%llu] ERROR: block #%llu latency %llu != 10 cycles (%s...)\n",
                   (unsigned long long)cycle, (unsigned long long)received,
                   (unsigned long long)(cycle - e.accept_cycle), cd);
            errors++;
        }
        if (std::memcmp(got_d, e.data, 16) != 0) {
            char cg[33], ce[33];
            hex128(got_d, cg); hex128(e.data, ce);
            printf("[%llu] ERROR: block #%llu ciphertext mismatch\n  got: %s\n  exp: %s\n",
                   (unsigned long long)cycle, (unsigned long long)received, cg, ce);
            errors++;
        }
        if (std::memcmp(got_k, e.key, 16) != 0) {
            char cg[33], ce[33];
            hex128(got_k, cg); hex128(e.key, ce);
            printf("[%llu] ERROR: block #%llu out_key mismatch\n  got: %s\n  exp: %s\n",
                   (unsigned long long)cycle, (unsigned long long)received, cg, ce);
            errors++;
        }
    }
}

static void reset_dut() {
    dut.rstn = 0; dut.in_valid = 0;
    step(false, nullptr, nullptr);
    step(false, nullptr, nullptr);
    dut.rstn = 1;
    while (!expq.empty()) expq.pop();
}

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);

    // ---- Phase A: known-answer vectors, one-shot with idle gaps -----------
    const uint8_t pt_fips[16]  = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,
                                  0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    const uint8_t key_fips[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,
                                  0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f};
    const uint8_t exp_fips[16] = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,
                                  0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    const uint8_t pt_nist[16]  = {0x6b,0xc1,0xbe,0xe2,0x2e,0x40,0x9f,0x96,
                                  0xe9,0x3d,0x7e,0x11,0x73,0x93,0x17,0x2a};
    const uint8_t key_nist[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,
                                  0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
    const uint8_t exp_nist[16] = {0x3a,0xd7,0x7b,0xb4,0x0d,0x7a,0x36,0x60,
                                  0xa8,0x9e,0xca,0xf3,0x24,0x66,0xef,0x97};

    printf("Phase A: known-answer vectors (FIPS-197 C.1, SP800-38A)\n");
    reset_dut();
    uint8_t ref[16];
    struct { const uint8_t* pt; const uint8_t* key; const uint8_t* exp; const char* name; }
        vectors[] = { {pt_fips, key_fips, exp_fips, "FIPS-197 C.1"},
                      {pt_nist, key_nist, exp_nist, "SP800-38A  "} };
    for (auto& v : vectors) {
        // cross-check the software reference itself first
        aes128_encrypt_ref(v.pt, v.key, ref);
        if (std::memcmp(ref, v.exp, 16) != 0) {
            printf("  ERROR: software reference disagrees with %s known answer\n", v.name);
            errors++;
        }
        step(true, v.pt, v.key);
        for (int i = 0; i < 7; i++) step(false, nullptr, nullptr);  // idle gaps
    }
    printf("  done (sent=%llu received=%llu)\n",
           (unsigned long long)sent, (unsigned long long)received);

    // ---- random generator --------------------------------------------------
    std::mt19937_64 rng(0x41455331ULL);  // fixed seed: reproducible runs
    uint8_t d[16], k[16];
    auto rand_block = [&]() {
        uint64_t a = rng(), b = rng(), c = rng(), e = rng();
        for (int i = 0; i < 8; i++) {
            d[i]     = (uint8_t)(a >> (8*i)); d[8+i] = (uint8_t)(b >> (8*i));
            k[i]     = (uint8_t)(c >> (8*i)); k[8+i] = (uint8_t)(e >> (8*i));
        }
    };

    // ---- Phase B: back-to-back streaming (valid held high) ----------------
    printf("Phase B: 20000 back-to-back random blocks\n");
    for (int i = 0; i < 20000; i++) {
        rand_block();
        step(true, d, k);
    }
    printf("  done (sent=%llu received=%llu)\n",
           (unsigned long long)sent, (unsigned long long)received);

    // ---- Phase C: random valid gaps ----------------------------------------
    printf("Phase C: 5000 random-gap random blocks\n");
    for (int i = 0; i < 5000; i++) {
        rand_block();
        if (rng() % 3 == 0) step(true, d, k);
        else                step(false, nullptr, nullptr);
    }
    printf("  done (sent=%llu received=%llu)\n",
           (unsigned long long)sent, (unsigned long long)received);

    // ---- Phase D: mid-stream reset, then clean re-run ----------------------
    printf("Phase D: mid-stream reset\n");
    for (int i = 0; i < 5; i++) { rand_block(); step(true, d, k); }
    reset_dut();                                  // discard in-flight blocks
    for (int i = 0; i < 2000; i++) {
        rand_block();
        step(true, d, k);
    }
    printf("  done (sent=%llu received=%llu)\n",
           (unsigned long long)sent, (unsigned long long)received);

    // ---- drain and report --------------------------------------------------
    for (int i = 0; i < 40 && !expq.empty(); i++) step(false, nullptr, nullptr);
    if (!expq.empty()) {
        printf("ERROR: %zu blocks never completed\n", expq.size());
        errors++;
    }
    printf("\n==== aes1 verification: %s ====\n", errors ? "FAIL" : "PASS");
    printf("blocks sent=%llu received=%llu cycles=%llu errors=%llu\n",
           (unsigned long long)sent, (unsigned long long)received,
           (unsigned long long)cycle, (unsigned long long)errors);
    dut.final();
    return errors ? 1 : 0;
}
