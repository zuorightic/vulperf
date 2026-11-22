// 64-entry direct-mapped BTB with per-entry two-bit saturating counters.
// Reads see pre-update state; training commits at the clock edge.
module BranchPredictor #(
    parameter bit ENABLE_DYNAMIC = 1'b1
) (
    input  logic        clk,
    input  logic        rstn,
    input  logic [63:0] predict_pc,
    output logic [63:0] predicted_next_pc,
    output logic        predicted_hit,
    output logic        predicted_taken,
    input  logic        update_valid,
    input  logic [63:0] update_pc,
    input  logic [63:0] update_target,
    input  logic [63:0] update_actual_next_pc,
    input  logic [63:0] update_predicted_next_pc,
    input  logic        update_predicted_hit,
    input  logic        update_conditional,
    input  logic        update_taken,
    output logic [63:0] prediction_count,
    output logic [63:0] misprediction_count,
    output logic [63:0] btb_hit_count
);
    logic        valid [0:63];
    logic [55:0] tag [0:63];
    logic [63:0] target [0:63];
    logic        conditional [0:63];
    logic [1:0]  counter [0:63];
    logic [5:0] predict_index, update_index;
    logic update_matches;

    assign predict_index = predict_pc[7:2];
    assign update_index = update_pc[7:2];
    always_comb begin
        predicted_hit = ENABLE_DYNAMIC && valid[predict_index] && tag[predict_index] == predict_pc[63:8];
        predicted_taken = predicted_hit && (!conditional[predict_index] || counter[predict_index] >= 2);
        predicted_next_pc = predicted_taken ? target[predict_index] : predict_pc + 64'd4;
        update_matches = valid[update_index] && tag[update_index] == update_pc[63:8];
    end

    integer i;
    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) begin
            prediction_count <= 0;
            misprediction_count <= 0;
            btb_hit_count <= 0;
            for (i = 0; i < 64; i++) begin
                valid[i] <= 0;
                tag[i] <= 0;
                target[i] <= 0;
                conditional[i] <= 0;
                counter[i] <= 2'b01;
            end
        end else if (update_valid) begin
            prediction_count <= prediction_count + 1'b1;
            misprediction_count <= misprediction_count + (update_actual_next_pc != update_predicted_next_pc);
            btb_hit_count <= btb_hit_count + update_predicted_hit;
            if (ENABLE_DYNAMIC) begin
                valid[update_index] <= 1'b1;
                tag[update_index] <= update_pc[63:8];
                conditional[update_index] <= update_conditional;
                if (!update_matches || !update_conditional || update_taken)
                    target[update_index] <= update_target;
                if (update_matches && conditional[update_index] && update_conditional) begin
                    if (update_taken && counter[update_index] != 2'b11)
                        counter[update_index] <= counter[update_index] + 1'b1;
                    else if (!update_taken && counter[update_index] != 2'b00)
                        counter[update_index] <= counter[update_index] - 1'b1;
                end else begin
                    counter[update_index] <= 2'b01;
                end
            end
        end
    end
endmodule
