// Blocking RV64M datapath matching MDU.hpp. Input/output cycles cannot overlap.
module MDU (
    input logic clk,rstn,s1_valid,
    output logic s1_ready,
    input logic [3:0] s1_op,
    input logic s1_word,
    input logic [63:0] s1_lhs,s1_rhs,
    input logic sn_valid,
    output logic sn_ready,
    output logic [63:0] sn_result,
    output logic busy,
    output logic [5:0] remaining
);
    localparam logic [3:0] MUL=1,MULH=2,MULHSU=3,MULHU=4,DIV=5,REM=7,REMU=8;
    logic multiply,word_q,negative_q,dividend_negative_q,zero_q;
    logic [3:0] op_q;
    logic stage2;
    logic [5:0] groups;
    logic [63:0] p0,p1,p2,p3,high_base,original;
    logic [31:0] low32;
    logic [65:0] middle;
    typedef struct packed {
        logic [63:0] dividend;
        logic [64:0] divisor,remainder;
        logic [63:0] quotient;
    } div_t;
    div_t div_q,div_input,div_next;
    logic input_mul,lhs_signed,rhs_signed,lhs_neg,rhs_neg;
    logic [63:0] lhs_bits,rhs_bits,lhs_mag,rhs_mag,mask;
    logic [64:0] high;
    logic [127:0] product;
    logic [63:0] quotient,remainder_value,selected;

    // Two cascaded restoring steps: a fixed two-bit combinational stage.
    function automatic div_t two_bits(input div_t s);
        logic [64:0] r;
        for (int i=0;i<2;i++) begin
            r={s.remainder[63:0],s.dividend[63]};
            s.dividend=s.dividend<<1;
            s.quotient=s.quotient<<1;
            if (r>=s.divisor) begin r=r-s.divisor;s.quotient[0]=1;end
            s.remainder=r;
        end
        return s;
    endfunction
    always_comb begin
        input_mul=s1_op>=MUL && s1_op<=MULHU;
        lhs_signed=input_mul ? !s1_word && (s1_op==MULH || s1_op==MULHSU) : s1_op==DIV || s1_op==REM;
        rhs_signed=input_mul ? !s1_word && s1_op==MULH : s1_op==DIV || s1_op==REM;
        mask=s1_word ? 64'hffffffff : '1;
        lhs_bits=s1_lhs & mask; rhs_bits=s1_rhs & mask;
        lhs_neg=lhs_signed && (s1_word ? lhs_bits[31] : lhs_bits[63]);
        rhs_neg=rhs_signed && (s1_word ? rhs_bits[31] : rhs_bits[63]);
        lhs_mag=lhs_neg ? (64'd0-lhs_bits)&mask : lhs_bits;
        rhs_mag=rhs_neg ? (64'd0-rhs_bits)&mask : rhs_bits;
        div_input=div_q;
        if (!busy) begin
            div_input.dividend=lhs_mag;div_input.divisor={1'b0,rhs_mag};
            div_input.remainder=0;div_input.quotient=0;
        end
        div_next=two_bits(div_input);
    end
    // Output stage completes multiplication carry/sign or division group 32.
    always_comb begin
        high={1'b0,high_base}+{31'd0,middle[65:32]};
        product={high[63:0],middle[31:0],low32};
        if (negative_q) product=128'd0-product;
        quotient=negative_q ? 64'd0-div_next.quotient : div_next.quotient;
        remainder_value=dividend_negative_q ? 64'd0-div_next.remainder[63:0] : div_next.remainder[63:0];
        if (multiply) selected=op_q==MUL || word_q ? product[63:0] : product[127:64];
        else begin
            selected=op_q==REM || op_q==REMU ? remainder_value : quotient;
            if (zero_q) selected=op_q==REM || op_q==REMU ? original : '1;
        end
        sn_result=word_q ? {{32{selected[31]}},selected[31:0]} : selected;
    end
    assign s1_ready=!busy;
    assign sn_ready=busy && (multiply ? stage2 : groups==31);
    assign remaining=!busy ? 6'd0 : multiply ? (stage2 ? 6'd1 : 6'd2) : 6'd32-groups;
    always_ff @(posedge clk) begin
        if (!rstn) begin
            busy<=0;multiply<=0;word_q<=0;negative_q<=0;dividend_negative_q<=0;zero_q<=0;
            op_q<=0;stage2<=0;groups<=0;p0<=0;p1<=0;p2<=0;p3<=0;
            high_base<=0;original<=0;low32<=0;middle<=0;div_q<='0;
        end else begin
            if (sn_valid && sn_ready) busy<=0;
            if (busy && multiply && !stage2) begin
                low32<=p0[31:0];
                middle<={34'd0,p0[63:32]}+{2'd0,p1}+{2'd0,p2};
                high_base<=p3;stage2<=1;
            end
            if (busy && !multiply && groups<31) begin div_q<=div_next;groups<=groups+1'b1;end
            if (s1_valid && s1_ready) begin
                busy<=1;multiply<=input_mul;word_q<=s1_word;op_q<=s1_op;
                negative_q<=lhs_neg^rhs_neg;
                if (input_mul) begin
                    p0<=lhs_mag[31:0]*rhs_mag[31:0];p1<=lhs_mag[31:0]*rhs_mag[63:32];
                    p2<=lhs_mag[63:32]*rhs_mag[31:0];p3<=lhs_mag[63:32]*rhs_mag[63:32];stage2<=0;
                end else begin
                    div_q<=div_next;groups<=1;dividend_negative_q<=lhs_neg;
                    zero_q<=rhs_bits==0;original<=lhs_bits;
                end
            end
        end
    end
endmodule
