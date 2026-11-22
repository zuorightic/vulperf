// Finite, non-zero floating-point significand divider/square-rooter.
// The caller handles IEEE special cases and rounding.  This unit intentionally
// retains the VUL implementation's 64 iteration response latency.
module FPDivSqrt (
    input  logic         clk,
    input  logic         rstn,
    input  logic         req_valid,
    output logic         req_ready,
    input  logic         req_sqrt,
    input  logic         req_sign,
    input  logic [63:0]  req_significand_a,
    input  logic [63:0]  req_significand_b,
    input  logic signed [31:0] req_scale,
    output logic         resp_valid,
    input  logic         resp_ready,
    output logic         resp_sign,
    output logic [255:0] resp_magnitude,
    output logic signed [31:0] resp_scale,
    output logic         busy
);
    logic sqrt_q, sign_q;
    logic signed [31:0] scale_q;
    logic [6:0] iteration_q;

    logic [64:0] div_divisor_q, div_remainder_q;
    logic [127:0] div_quotient_q;
    logic [127:0] sqrt_radicand_q;
    logic [129:0] sqrt_remainder_q;
    logic [63:0] sqrt_root_q;

    logic [64:0] div_remainder_next;
    logic [127:0] div_quotient_next;
    logic [127:0] sqrt_radicand_next;
    logic [129:0] sqrt_remainder_next, sqrt_trial;
    logic [63:0] sqrt_root_next;
    logic signed [31:0] sqrt_adjusted_scale;

    assign req_ready = !busy;
    assign resp_valid = busy && (iteration_q == 7'd64);
    assign resp_sign = sign_q;
    assign resp_scale = scale_q;

    always_comb begin
        div_remainder_next = div_remainder_q << 1;
        div_quotient_next = div_quotient_q << 1;
        if (div_remainder_next >= div_divisor_q) begin
            div_remainder_next = div_remainder_next - div_divisor_q;
            div_quotient_next[0] = 1'b1;
        end

        sqrt_radicand_next = sqrt_radicand_q << 2;
        sqrt_remainder_next = sqrt_remainder_q << 2;
        sqrt_remainder_next[1:0] = sqrt_radicand_q[127:126];
        sqrt_trial = ({66'd0, sqrt_root_q} << 2) | 130'd1;
        sqrt_root_next = sqrt_root_q << 1;
        if (sqrt_remainder_next >= sqrt_trial) begin
            sqrt_remainder_next = sqrt_remainder_next - sqrt_trial;
            sqrt_root_next[0] = 1'b1;
        end
        sqrt_adjusted_scale = req_scale[0] ? req_scale - 1 : req_scale;
    end

    always_comb begin
        resp_magnitude = '0;
        if (sqrt_q) begin
            resp_magnitude[63:0] = sqrt_root_q;
            resp_magnitude[0] = resp_magnitude[0] | (|sqrt_remainder_q);
        end else begin
            resp_magnitude[127:0] = div_quotient_q;
            resp_magnitude[0] = resp_magnitude[0] | (|div_remainder_q);
        end
    end

    always_ff @(posedge clk or negedge rstn) begin
        if (!rstn) begin
            busy <= 1'b0;
            sqrt_q <= 1'b0;
            sign_q <= 1'b0;
            scale_q <= '0;
            iteration_q <= '0;
            div_divisor_q <= '0;
            div_remainder_q <= '0;
            div_quotient_q <= '0;
            sqrt_radicand_q <= '0;
            sqrt_remainder_q <= '0;
            sqrt_root_q <= '0;
        end else if (resp_valid && resp_ready) begin
            busy <= 1'b0;
        end else if (busy && iteration_q < 7'd64) begin
            iteration_q <= iteration_q + 1'b1;
            if (sqrt_q) begin
                sqrt_radicand_q <= sqrt_radicand_next;
                sqrt_remainder_q <= sqrt_remainder_next;
                sqrt_root_q <= sqrt_root_next;
            end else begin
                div_remainder_q <= div_remainder_next;
                div_quotient_q <= div_quotient_next;
            end
        end else if (req_valid && req_ready) begin
            busy <= 1'b1;
            sqrt_q <= req_sqrt;
            sign_q <= req_sign;
            iteration_q <= '0;
            if (req_sqrt) begin
                sqrt_radicand_q <= ({64'd0, req_significand_a} << (req_scale[0] ? 65 : 64));
                sqrt_remainder_q <= '0;
                sqrt_root_q <= '0;
                scale_q <= (sqrt_adjusted_scale >>> 1) - 32;
            end else begin
                div_divisor_q <= {1'b0, req_significand_b};
                div_remainder_q <= {1'b0, req_significand_a} >= {1'b0, req_significand_b} ?
                                   {1'b0, req_significand_a} - {1'b0, req_significand_b} : {1'b0, req_significand_a};
                div_quotient_q <= ({1'b0, req_significand_a} >= {1'b0, req_significand_b}) ? 128'd1 : 128'd0;
                scale_q <= req_scale - 64;
            end
        end
    end
endmodule
