// Test a reset assertion without any clock edge. Compiled against the generated
// CompareFPDivSqrt wrapper, which instantiates translated and reference RTL.
// The reference generation no longer exports ``busy``; ``req_ready`` is the same
// information and is compared instead.
#include "VCompareFPDivSqrt.h"
#include <cstdlib>
#include <iostream>

static void check(bool condition) {
    if (!condition) {
        std::cerr << "FPDivSqrt asynchronous reset mismatch\n";
        std::exit(1);
    }
}

static void tick(VCompareFPDivSqrt& dut) {
    dut.clk = 0; dut.eval();
    dut.clk = 1; dut.eval();
    dut.clk = 0; dut.eval();
}

int main() {
    VCompareFPDivSqrt dut;
    dut.rstn = 0; tick(dut);
    dut.rstn = 1;
    unsigned tests = 0;
    for (unsigned sqrt = 0; sqrt < 2; ++sqrt) {
        for (unsigned age = 0; age <= 66; ++age) {
            for (unsigned clock_level = 0; clock_level < 2; ++clock_level) {
                dut.req_valid = 1;
                dut.req_sqrt = sqrt;
                dut.req_sign = 1;
                dut.req_scale = uint32_t(-53);
                dut.req_significand_a = 0x1fedcba9876543ULL;
                dut.req_significand_b = 0x123456789abcdeULL;
                dut.resp_ready = 0;
                tick(dut);
                dut.req_valid = 0;
                for (unsigned i = 0; i < age; ++i) tick(dut);
                // Establish either clock level before asserting reset.
                dut.clk = clock_level; dut.eval();
                check(!dut.req_ready && !dut.ref_req_ready);
                dut.rstn = 0; dut.eval();
                check(dut.req_ready && dut.ref_req_ready);
                check(!dut.resp_valid && !dut.ref_resp_valid);
                check(!dut.resp_sign && !dut.ref_resp_sign && !dut.resp_scale && !dut.ref_resp_scale);
                check(!dut.debug_iteration_q && !dut.ref_debug_iteration_q);
                check(!dut.debug_sqrt_root_q && !dut.ref_debug_sqrt_root_q);
                for (unsigned i = 0; i < 8; ++i)
                    check(!dut.resp_magnitude[i] && !dut.ref_resp_magnitude[i]);
                // Releasing reset without an edge must not resurrect state.
                dut.rstn = 1; dut.eval();
                check(dut.req_ready && dut.ref_req_ready);
                ++tests;
            }
        }
    }
    std::cout << "PASS: " << tests << " asynchronous reset assertions at both clock levels\n";
}
