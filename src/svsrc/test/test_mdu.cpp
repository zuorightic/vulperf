#include "VMDU.h"
#include "verilated.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>

static void tick(VMDU& dut) {
    dut.clk = 0;
    dut.eval();
    dut.clk = 1;
    dut.eval();
}

static uint64_t run(VMDU& dut, uint8_t op, bool word, uint64_t lhs, uint64_t rhs,
                    unsigned max_cycles = 40) {
    dut.s1_op = op;
    dut.s1_word = word;
    dut.s1_lhs = lhs;
    dut.s1_rhs = rhs;
    dut.s1_valid = 1;
    dut.sn_valid = 0;
    dut.eval();
    assert(dut.s1_ready);
    tick(dut);
    dut.s1_valid = 0;
    const unsigned ready_age = op <= 4 ? 2 : 31;
    for (unsigned cycle = 0; cycle < max_cycles; ++cycle) {
        dut.sn_valid = 1;
        dut.eval();
        assert(dut.busy && !dut.s1_ready);
        assert(dut.remaining == ready_age - cycle);
        assert(bool(dut.sn_ready) == (cycle + 1 == ready_age));
        if (dut.sn_ready) {
            const uint64_t result = dut.sn_result;
            dut.sn_valid = 0;
            dut.s1_valid = 1;
            dut.s1_lhs = 123; dut.s1_rhs = 456;
            for (int i=0;i<3;++i) {
                tick(dut);
                assert(dut.sn_ready && !dut.s1_ready && dut.sn_result==result && dut.remaining==1);
            }
            dut.sn_valid = 1;
            tick(dut);
            dut.sn_valid = 0;
            dut.s1_valid = 0;
            assert(!dut.busy && dut.s1_ready && !dut.sn_ready && dut.remaining==0);
            return result;
        }
        tick(dut);
    }
    assert(false && "MDU did not respond within its architectural latency");
    return 0;
}

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);
    VMDU dut;
    dut.rstn = 0;
    dut.s1_valid = 0;
    dut.sn_valid = 0;
    tick(dut);
    dut.rstn = 1;

    // RV64M encodings from header.hpp: MUL=1, DIV=5, REM=7.
    assert(run(dut, 1, false, 7, 9) == 63);
    const uint64_t signed_div = run(dut, 5, false, static_cast<uint64_t>(-101), 9);
    assert(signed_div == static_cast<uint64_t>(-11));
    assert(run(dut, 7, false, static_cast<uint64_t>(-101), 9) == static_cast<uint64_t>(-2));
    assert(run(dut, 5, true, 0x80000000ULL, 0xffffffffULL) == 0xffffffff80000000ULL);
    std::mt19937_64 rng(911);
    for (unsigned op=1;op<=8;++op) for (unsigned w=0;w<2;++w) {
        if (w && op>=2 && op<=4) continue;
        for (int i=0;i<200;++i) {
            uint64_t a=rng(),b=rng(),expected;
            if(i==0) b=0;
            if(i==1) {a=w?0x80000000ULL:0x8000000000000000ULL;b=~0ULL;}
            uint64_t x=w?uint32_t(a):a,y=w?uint32_t(b):b;
            if(op==1) expected=x*y;
            else if(op<=4) {
                unsigned __int128 p=(unsigned __int128)x*y;
                expected=uint64_t(p>>64);
                if(op<=3 && (x>>63)) expected-=y;
                if(op==2 && (y>>63)) expected-=x;
            } else if(op==6 || op==8) expected=y ? (op==6?x/y:x%y) : (op==6?~0ULL:x);
            else {
                int64_t sx=w?int64_t(int32_t(x)):int64_t(x),sy=w?int64_t(int32_t(y)):int64_t(y);
                if(!sy) expected=op==5?~0ULL:uint64_t(sx);
                else if(sx==INT64_MIN && sy==-1) expected=op==5?uint64_t(sx):0;
                else expected=op==5?uint64_t(sx/sy):uint64_t(sx%sy);
            }
            if(w) expected=uint64_t(int64_t(int32_t(expected)));
            assert(run(dut,op,w,a,b)==expected);
        }
    }
    std::cout << "MDU latency, signed arithmetic, W sign extension, and response handshake: PASS\n";
}
