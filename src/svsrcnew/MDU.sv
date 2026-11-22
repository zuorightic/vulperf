// Blocking RV64M datapath.  The interface permits only one in-flight
// operation; the internal datapath is pipelined to keep each cycle shallow.
module MDU (
    input logic clk,rstn,s1_valid,
    output logic s1_ready,
    input logic [3:0] s1_op,
    input logic s1_word,
    input logic [63:0] s1_lhs,s1_rhs,
    input logic sn_valid,
    output logic sn_ready,
    output logic [63:0] sn_result,
    output logic busy
);
    localparam logic [3:0] MUL=1,MULH=2,MULHSU=3,MULHU=4,DIV=5,REM=7,REMU=8;

    typedef enum logic [3:0] {
        IDLE, PREP, MUL_TERM, MUL_SHIFT, MUL_ACC, MUL_FINISH,
        DIV_RUN, DIV_FINISH, RESULT, RESPONSE
    } state_t;

    typedef struct packed {
        logic [63:0] dividend;
        logic [64:0] divisor,remainder;
        logic [63:0] quotient;
    } div_t;

    state_t state;
    logic [3:0] op_q;
    logic word_q,multiply,negative_q,dividend_negative_q,zero_q;
    logic [5:0] groups;
    logic [63:0] lhs_q,rhs_q,original,lhs_mag,rhs_mag;
    logic [1:0] mul_a_index,mul_b_index;
    logic [127:0] product;
    logic [31:0] mul_term,mul_term_q;
    logic [127:0] mul_partial,mul_partial_q;
    logic [2:0] mul_shift_words;
    div_t div_work,div_next;
    logic [63:0] selected;
    logic [63:0] selected_sext;

    function automatic div_t divide_step(input div_t s);
        logic [64:0] r;
        begin
            r={s.remainder[63:0],s.dividend[63]};
            s.dividend=s.dividend<<1;
            s.quotient=s.quotient<<1;
            if (r>=s.divisor) begin
                r=r-s.divisor;
                s.quotient[0]=1'b1;
            end
            s.remainder=r;
            return s;
        end
    endfunction

    function automatic logic [15:0] lhs_chunk(
        input logic [63:0] value,
        input logic [1:0] index
    );
        begin
            case (index)
                2'd0: return value[15:0];
                2'd1: return value[31:16];
                2'd2: return value[47:32];
                default: return value[63:48];
            endcase
        end
    endfunction

    function automatic logic [15:0] rhs_chunk(
        input logic [63:0] value,
        input logic [1:0] index
    );
        begin
            return lhs_chunk(value,index);
        end
    endfunction

    function automatic logic [127:0] shifted_partial(
        input logic [31:0] partial,
        input logic [2:0] shift_words
    );
        begin
            case (shift_words)
                3'd0: return {96'd0,partial};
                3'd1: return {80'd0,partial,16'd0};
                3'd2: return {64'd0,partial,32'd0};
                3'd3: return {48'd0,partial,48'd0};
                3'd4: return {32'd0,partial,64'd0};
                3'd5: return {16'd0,partial,80'd0};
                default: return {partial,96'd0};
            endcase
        end
    endfunction

    logic input_mul,input_lhs_signed,input_rhs_signed,input_lhs_neg,input_rhs_neg;
    logic [63:0] input_lhs_bits,input_rhs_bits,input_mask;
    logic prep_lhs_signed,prep_rhs_signed,prep_lhs_neg,prep_rhs_neg;
    logic [63:0] prep_lhs_bits,prep_rhs_bits,prep_mask,
                 prep_lhs_mag,prep_rhs_mag;
    always_comb begin
        input_mul=s1_op>=MUL && s1_op<=MULHU;
        input_lhs_signed=input_mul ? !s1_word && (s1_op==MULH || s1_op==MULHSU) :
                                      s1_op==DIV || s1_op==REM;
        input_rhs_signed=input_mul ? !s1_word && (s1_op==MULH) :
                                      s1_op==DIV || s1_op==REM;
        input_mask=s1_word ? 64'hffffffff : '1;
        input_lhs_bits=s1_lhs & input_mask;
        input_rhs_bits=s1_rhs & input_mask;
        input_lhs_neg=input_lhs_signed &&
            (s1_word ? input_lhs_bits[31] : input_lhs_bits[63]);
        input_rhs_neg=input_rhs_signed &&
            (s1_word ? input_rhs_bits[31] : input_rhs_bits[63]);
    end

    always_comb begin
        prep_mask=word_q ? 64'hffffffff : '1;
        prep_lhs_bits=lhs_q & prep_mask;
        prep_rhs_bits=rhs_q & prep_mask;
        prep_lhs_signed=multiply ?
            !word_q && (op_q==MULH || op_q==MULHSU) :
            op_q==DIV || op_q==REM;
        prep_rhs_signed=multiply ? !word_q && (op_q==MULH) :
                                    op_q==DIV || op_q==REM;
        prep_lhs_neg=prep_lhs_signed &&
            (word_q ? prep_lhs_bits[31] : prep_lhs_bits[63]);
        prep_rhs_neg=prep_rhs_signed &&
            (word_q ? prep_rhs_bits[31] : prep_rhs_bits[63]);
        prep_lhs_mag=prep_lhs_neg ? (64'd0-prep_lhs_bits)&prep_mask : prep_lhs_bits;
        prep_rhs_mag=prep_rhs_neg ? (64'd0-prep_rhs_bits)&prep_mask : prep_rhs_bits;
    end

    always_comb begin
        div_next=divide_step(div_work);
    end

    always_comb begin
        mul_term=lhs_chunk(lhs_mag,mul_a_index)*
                 rhs_chunk(rhs_mag,mul_b_index);
        mul_shift_words={1'b0,mul_a_index}+{1'b0,mul_b_index};
        mul_partial=shifted_partial(mul_term_q,mul_shift_words);
    end

    always_comb begin
        selected_sext=word_q ? {{32{selected[31]}},selected[31:0]} : selected;
    end

    assign busy=state!=IDLE;
    assign s1_ready=state==IDLE;
    assign sn_ready=state==RESPONSE;

    always_ff @(posedge clk) begin
        if (!rstn) begin
            state<=IDLE;
            op_q<=0; word_q<=0; multiply<=0; negative_q<=0;
            dividend_negative_q<=0; zero_q<=0; groups<=0;
            lhs_q<=0; rhs_q<=0; original<=0; lhs_mag<=0; rhs_mag<=0;
            mul_a_index<=0; mul_b_index<=0; product<=0;
            mul_term_q<=0; mul_partial_q<=0;
            div_work<='0; selected<=0; sn_result<=0;
        end else begin
            case (state)
                IDLE: if (s1_valid) begin
                    lhs_q<=s1_lhs;
                    rhs_q<=s1_rhs;
                    op_q<=s1_op;
                    word_q<=s1_word;
                    multiply<=input_mul;
                    state<=PREP;
                end
                PREP: begin
                    lhs_mag<=prep_lhs_mag;
                    rhs_mag<=prep_rhs_mag;
                    negative_q<=prep_lhs_neg^prep_rhs_neg;
                    original<=prep_lhs_bits;
                    if (multiply) begin
                        product<=0;
                        mul_a_index<=0;
                        mul_b_index<=0;
                        state<=MUL_TERM;
                    end else begin
                        dividend_negative_q<=prep_lhs_neg;
                        zero_q<=prep_rhs_bits==0;
                        div_work.dividend<=prep_lhs_mag;
                        div_work.divisor<={1'b0,prep_rhs_mag};
                        div_work.remainder<=0;
                        div_work.quotient<=0;
                        groups<=0;
                        state<=DIV_RUN;
                    end
                end
                MUL_TERM: begin
                    mul_term_q<=mul_term;
                    state<=MUL_SHIFT;
                end
                MUL_SHIFT: begin
                    mul_partial_q<=mul_partial;
                    state<=MUL_ACC;
                end
                MUL_ACC: begin
                    product<=product+mul_partial_q;
                    if (mul_a_index==2'd3 && mul_b_index==2'd3)
                        state<=MUL_FINISH;
                    else
                        state<=MUL_TERM;
                    if (mul_b_index!=2'd3)
                        mul_b_index<=mul_b_index+1'b1;
                    else if (!(mul_a_index==2'd3 && mul_b_index==2'd3)) begin
                        mul_b_index<=0;
                        mul_a_index<=mul_a_index+1'b1;
                    end
                end
                MUL_FINISH: begin
                    if (op_q==MUL || word_q)
                        selected<=negative_q ? 64'd0-product[63:0] :
                                                product[63:0];
                    else
                        selected<=negative_q ?
                            64'd0-product[127:64]-
                                64'(product[63:0]!=64'd0) :
                                                product[127:64];
                    state<=RESULT;
                end
                DIV_RUN: begin
                    div_work<=div_next;
                    groups<=groups+1'b1;
                    if (groups==63)
                        state<=DIV_FINISH;
                end
                DIV_FINISH: begin
                    if (op_q==REM || op_q==REMU) begin
                        selected<=div_work.remainder[63:0];
                        if (dividend_negative_q)
                            selected<=64'd0-div_work.remainder[63:0];
                    end else begin
                        selected<=div_work.quotient;
                        if (negative_q)
                            selected<=64'd0-div_work.quotient;
                    end
                    if (zero_q)
                        selected<=op_q==REM || op_q==REMU ? original : '1;
                    state<=RESULT;
                end
                RESULT: begin
                    sn_result<=selected_sext;
                    state<=RESPONSE;
                end
                RESPONSE: if (sn_valid)
                    state<=IDLE;
                default: state<=IDLE;
            endcase
        end
    end
endmodule
