// Compiled by test_branch_predictor.py against translated and reference RTL.
#include "VCompareBranchPredictor.h"
#include <cstdlib>
#include <iostream>

static void check(bool value) { if (!value) std::exit(1); }
static void tick(VCompareBranchPredictor& dut) {
    dut.clk=0; dut.eval(); dut.clk=1; dut.eval(); dut.clk=0; dut.eval();
}

int main() {
    VCompareBranchPredictor dut;
    dut.rstn=0; tick(dut); dut.rstn=1;
    // Populate an entry and nonzero counters.
    dut.update_valid=1; dut.update_pc=0x1000; dut.update_target=0x2000;
    dut.update_actual_next_pc=0x2000; dut.update_predicted_next_pc=0x1004;
    dut.update_conditional=1; dut.update_taken=1; dut.update_predicted_hit=0;
    tick(dut); dut.update_valid=0;
    for (unsigned level=0; level<2; ++level) {
        dut.clk=level; dut.eval();
        check(dut.prediction_count && dut.ref_prediction_count);
        dut.rstn=0; dut.eval();  // No clock edge: asynchronous assertion.
        check(!dut.prediction_count && !dut.misprediction_count && !dut.btb_hit_count);
        check(!dut.ref_prediction_count && !dut.ref_misprediction_count && !dut.ref_btb_hit_count);
        check(!dut.predicted_hit && !dut.ref_predicted_hit);
        dut.rstn=1; tick(dut);
        dut.update_valid=1; tick(dut); dut.update_valid=0;
    }
    std::cout << "PASS: generated and reference asynchronous reset behavior\n";
}
