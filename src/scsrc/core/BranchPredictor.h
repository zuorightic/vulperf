// Synthesizable SystemC mirror of svsrc/core/BranchPredictor.sv.
//
// 64-entry direct-mapped BTB with per-entry two-bit saturating counters.
// Reads see pre-update state; training commits at the clock edge, so the
// predict/update timing is identical to the SystemVerilog module, including
// its asynchronous active-low reset.
#ifndef SCSRC_CORE_BRANCHPREDICTOR_H
#define SCSRC_CORE_BRANCHPREDICTOR_H

#include <systemc>

SC_MODULE(BranchPredictor) {
    using u2  = sc_dt::sc_uint<2>;
    using u6  = sc_dt::sc_uint<6>;
    using u56 = sc_dt::sc_uint<56>;
    using u64 = sc_dt::sc_uint<64>;

    static constexpr bool ENABLE_DYNAMIC = true;  // matches #(.ENABLE_DYNAMIC(1'b1))
    static constexpr int ENTRIES = 64;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_in<u64> predict_pc{"predict_pc"};
    sc_core::sc_out<u64> predicted_next_pc{"predicted_next_pc"};
    sc_core::sc_out<bool> predicted_hit{"predicted_hit"};
    sc_core::sc_out<bool> predicted_taken{"predicted_taken"};
    sc_core::sc_in<bool> update_valid{"update_valid"};
    sc_core::sc_in<u64> update_pc{"update_pc"};
    sc_core::sc_in<u64> update_target{"update_target"};
    sc_core::sc_in<u64> update_actual_next_pc{"update_actual_next_pc"};
    sc_core::sc_in<u64> update_predicted_next_pc{"update_predicted_next_pc"};
    sc_core::sc_in<bool> update_predicted_hit{"update_predicted_hit"};
    sc_core::sc_in<bool> update_conditional{"update_conditional"};
    sc_core::sc_in<bool> update_taken{"update_taken"};
    sc_core::sc_out<u64> prediction_count{"prediction_count"};
    sc_core::sc_out<u64> misprediction_count{"misprediction_count"};
    sc_core::sc_out<u64> btb_hit_count{"btb_hit_count"};

    SC_CTOR(BranchPredictor) {
        SC_METHOD(eval);
        sensitive << clk.pos() << rstn.neg() << predict_pc << update_valid << update_pc
                  << update_target << update_actual_next_pc << update_predicted_next_pc
                  << update_predicted_hit << update_conditional << update_taken;
    }

    void eval() {
        if (!rstn.read()) {
            reset_state();
        } else if (clk.posedge()) {
            seq();
        }
        comb();
    }

    void reset_state() {
        st_prediction_count = u64(0);
        st_misprediction_count = u64(0);
        st_btb_hit_count = u64(0);
        for (int i = 0; i < ENTRIES; ++i) {
            valid[i] = false;
            tag[i] = u56(0);
            target[i] = u64(0);
            conditional[i] = false;
            counter[i] = u2(1);
        }
    }

    void comb() {
        const u6 predict_index = u6(predict_pc.read().range(7, 2));
        const u56 predict_tag = u56(predict_pc.read().range(63, 8));
        const u6 update_index = u6(update_pc.read().range(7, 2));

        c_predicted_hit = ENABLE_DYNAMIC && valid[predict_index.to_uint()] &&
                          (tag[predict_index.to_uint()] == predict_tag);
        c_predicted_taken = c_predicted_hit &&
                            (!conditional[predict_index.to_uint()] ||
                             counter[predict_index.to_uint()] >= u2(2));
        c_predicted_next_pc = c_predicted_taken ? target[predict_index.to_uint()]
                                                : u64(u64(predict_pc.read()) + 4);
        c_update_matches = valid[update_index.to_uint()] &&
                           (tag[update_index.to_uint()] == u56(update_pc.read().range(63, 8)));

        predicted_next_pc.write(c_predicted_next_pc);
        predicted_hit.write(c_predicted_hit);
        predicted_taken.write(c_predicted_taken);
        prediction_count.write(st_prediction_count);
        misprediction_count.write(st_misprediction_count);
        btb_hit_count.write(st_btb_hit_count);
    }

    void seq() {
        if (!update_valid.read()) return;
        const unsigned index = update_pc.read().range(7, 2).to_uint();
        // Old entry state, as read by the nonblocking block in the RTL.
        const bool old_conditional = conditional[index];
        const u2 old_counter = counter[index];
        const bool taken = update_taken.read();

        st_prediction_count = u64(st_prediction_count + 1);
        st_misprediction_count = u64(
            st_misprediction_count +
            ((update_actual_next_pc.read() != update_predicted_next_pc.read()) ? 1 : 0));
        st_btb_hit_count = u64(st_btb_hit_count + (update_predicted_hit.read() ? 1 : 0));

        if (ENABLE_DYNAMIC) {
            valid[index] = true;
            tag[index] = u56(update_pc.read().range(63, 8));
            conditional[index] = update_conditional.read();
            if (!c_update_matches || !update_conditional.read() || taken)
                target[index] = u64(update_target.read());
            if (c_update_matches && old_conditional && update_conditional.read()) {
                if (taken && old_counter != u2(3)) counter[index] = u2(old_counter + 1);
                else if (!taken && old_counter != u2(0)) counter[index] = u2(old_counter - 1);
            } else {
                counter[index] = u2(1);
            }
        }
    }

    // Registers
    bool valid[ENTRIES]{};
    u56 tag[ENTRIES]{};
    u64 target[ENTRIES]{};
    bool conditional[ENTRIES]{};
    u2 counter[ENTRIES]{};
    u64 st_prediction_count{0}, st_misprediction_count{0}, st_btb_hit_count{0};

    // Combinational nets
    u64 c_predicted_next_pc{0};
    bool c_predicted_hit{false}, c_predicted_taken{false}, c_update_matches{false};
};

#endif  // SCSRC_CORE_BRANCHPREDICTOR_H
