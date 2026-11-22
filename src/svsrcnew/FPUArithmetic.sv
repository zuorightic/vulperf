// Standalone arithmetic pipeline of the RV64FD unit: FADD/FSUB, FMUL and the
// fused FMADD/FMSUB/FNMSUB/FNMADD family.
//
// Interface and latch style follow FPDivSqrt: one in-flight request
// (req_valid/req_ready) and a stored response (resp_valid/resp_ready) that is
// presented in the cycle its producing state is entered and held until it is
// consumed.  Ports are plain vectors; the packed operand/intermediate types are
// module-local.  Operand unpacking and the shared normalization, rounding and
// encoding stages stay in the FPU.
module FPUArithmetic (
    input  logic         clk,
    input  logic         rstn,
    input  logic         req_valid,
    output logic         req_ready,
    input  logic [1:0]   req_class,        // 0=add, 1=subtract, 2=multiply, 3=fused
    input  logic         req_neg_product,  // fused: negate the product
    input  logic         req_neg_c,        // fused: negate the third operand
    input  logic         req_d,            // double-precision operands
    input  logic [2:0]   req_rm,           // rounding mode (zero-sign fix-up)
    input  logic [153:0] req_a,
    input  logic [153:0] req_b,
    input  logic [153:0] req_c,
    output logic         resp_valid,
    input  logic         resp_ready,
    output logic [358:0] resp_result
);
    localparam logic [1:0] CLASS_ADD=2'd0, CLASS_SUB=2'd1,
                           CLASS_MUL=2'd2, CLASS_FUSED=2'd3;

    typedef struct packed {
        logic sign, zero, inf, nan, snan;
        logic signed [31:0] exponent;
        logic [52:0] sig;
        logic [63:0] raw;
    } operand_t;

    typedef struct packed { logic direct; logic [63:0] value; logic [4:0] flags; logic sign; logic [255:0] magnitude; logic signed [31:0] scale; } intermediate_t;

function automatic logic [63:0] canonical_nan(input logic d);
    return d ? 64'h7ff8000000000000 : 64'hffffffff7fc00000;
endfunction
function automatic logic [63:0] infinity(input logic s, input logic d);
    return d ? {s,11'h7ff,52'd0} : {32'hffffffff,s,8'hff,23'd0};
endfunction
function automatic logic [63:0] signed_zero(input logic s, input logic d);
    return d ? {s,63'd0} : {32'hffffffff,s,31'd0};
endfunction
function automatic logic [255:0] right_jam(input logic [255:0] x, input integer amount);
    logic [255:0] y;
    logic sticky;
    begin
        y = amount >= 256 ? '0 : x >> amount;
        sticky = amount >= 256 ? |x : |(x << (256-amount));
        if (amount == 0) sticky = 0;
        y[0] = y[0] | sticky;
        return y;
    end
endfunction

function automatic logic [15:0] sig_chunk(input logic [52:0] value,
                                          input logic [1:0] index);
    begin
        case (index)
            2'd0: sig_chunk=value[15:0];
            2'd1: sig_chunk=value[31:16];
            2'd2: sig_chunk=value[47:32];
            default: sig_chunk={11'd0,value[52:48]};
        endcase
    end
endfunction
function automatic intermediate_t add_calc(input operand_t a, b_input, input logic is_double, subtract, input logic [2:0] rm);
    operand_t b;
    logic [255:0] mag_a, mag_b, magnitude;
    logic signed [31:0] scale_a, scale_b, common_scale, round_scale;
    logic round_sign;
    logic special;
    logic [63:0] special_result;
    logic [4:0] special_flags;
    logic zero_sum;

    begin
        b=b_input;
        if (subtract) begin b.sign=~b.sign; b.raw=b.raw^(is_double?64'h8000_0000_0000_0000:64'h0000_0000_8000_0000); end
        special_result=0; special_flags=0; special=0;
        mag_a=0; mag_b=0; magnitude=0; scale_a=0; scale_b=0; common_scale=0; round_scale=0; round_sign=0; zero_sum=0;
        if (a.nan || b.nan) begin special_result=is_double?64'h7ff8_0000_0000_0000:64'hffff_ffff_7fc0_0000; special_flags=(a.snan||b.snan)?5'b10000:0; special=1; end
        else if (a.inf && b.inf && a.sign!=b.sign) begin special_result=is_double?64'h7ff8_0000_0000_0000:64'hffff_ffff_7fc0_0000; special_flags=5'b10000; special=1; end
        else if (a.inf) begin special_result=is_double?{a.sign,11'h7ff,52'd0}:{32'hffff_ffff,a.sign,8'hff,23'd0}; special=1; end
        else if (b.inf) begin special_result=is_double?{b.sign,11'h7ff,52'd0}:{32'hffff_ffff,b.sign,8'hff,23'd0}; special=1; end
        else if (a.zero && b.zero) begin special_result=is_double?{(a.sign==b.sign)?a.sign:(rm==2),63'd0}:{32'hffff_ffff,(a.sign==b.sign)?a.sign:(rm==2),31'd0}; special=1; end
        else if (a.zero) begin special_result=is_double?b.raw:{32'hffff_ffff,b.raw[31:0]}; special=1; end
        else if (b.zero) begin special_result=is_double?a.raw:{32'hffff_ffff,a.raw[31:0]}; special=1; end
        else begin
            scale_a=a.exponent-(is_double?52:23); scale_b=b.exponent-(is_double?52:23);
            common_scale=(scale_a>=scale_b)?scale_a:scale_b;
            mag_a=right_jam({75'd0,a.sig,128'd0},common_scale-scale_a);
            mag_b=right_jam({75'd0,b.sig,128'd0},common_scale-scale_b);
            if (a.sign==b.sign) begin magnitude=mag_a+mag_b; round_sign=a.sign; zero_sum=((mag_a+mag_b)==0); end
            else if (mag_a>=mag_b) begin magnitude=mag_a-mag_b; round_sign=a.sign; zero_sum=((mag_a-mag_b)==0); end
            else begin magnitude=mag_b-mag_a; round_sign=b.sign; zero_sum=((mag_b-mag_a)==0); end
            if (zero_sum) round_sign=(rm==2);
            round_scale=common_scale-128;
        end
        return {special,special_result,special_flags,round_sign,magnitude,round_scale};
    end
endfunction

function automatic intermediate_t mul_calc(input operand_t a,b, input logic is_double);
    logic sign, special;
    logic [105:0] product;
    logic signed [31:0] scale;
    logic [63:0] special_value;
    logic [4:0] special_flags;

    begin
        sign = a.sign ^ b.sign;
        product = a.sig * b.sig; // Exact 53x53 product, shared by S and D.
        scale = a.exponent + b.exponent - (is_double ? 104 : 46);
        special = 1;
        special_value = canonical_nan(is_double);
        special_flags = 0;
        if (a.snan || b.snan) special_flags = 5'h10;
        else if (a.nan || b.nan) special_flags = 0;
        else if ((a.inf && b.zero) || (a.zero && b.inf)) special_flags = 5'h10;
        else if (a.inf || b.inf) special_value = infinity(sign, is_double);
        else if (a.zero || b.zero) special_value = signed_zero(sign, is_double);
        else special = 0;
        return {special,special_value,special_flags,sign,{150'd0,product},scale};
    end
endfunction

function automatic intermediate_t fma_calc(input operand_t a,b,c, input logic is_double, negate_product, negate_c, input logic [2:0] rm);
    logic product_sign, c_sign, sign, special;
    logic [105:0] product;
    logic [255:0] product_mag, c_mag, magnitude;
    logic signed [31:0] product_scale, c_scale, common_scale, scale;
    logic [63:0] special_value;
    logic [4:0] special_flags;

    begin

        product_sign = a.sign ^ b.sign ^ negate_product;
        c_sign = c.sign ^ negate_c;
        product = a.sig * b.sig;
        product_scale = a.exponent + b.exponent - (is_double ? 104 : 46);
        c_scale = c.exponent - (is_double ? 52 : 23);
        common_scale = product_scale >= c_scale ? product_scale : c_scale;
        // Preserve the reference's 128 low alignment bits and sticky rule.
        product_mag = right_jam({22'd0,product,128'd0}, common_scale-product_scale);
        c_mag = right_jam({75'd0,c.sig,128'd0}, common_scale-c_scale);
        if (product_sign == c_sign) begin
            magnitude = product_mag + c_mag;
            sign = product_sign;
        end else if (product_mag >= c_mag) begin
            magnitude = product_mag - c_mag;
            sign = product_sign;
        end else begin
            magnitude = c_mag - product_mag;
            sign = c_sign;
        end
        if (magnitude == 0) sign = product_sign == c_sign ? product_sign : rm == 3'd2;
        scale = common_scale - 128;
        special = 1;
        special_value = canonical_nan(is_double);
        special_flags = 0;
        if (a.snan || b.snan || c.snan || (a.inf && b.zero) || (a.zero && b.inf))
            special_flags = 5'h10;
        else if (a.nan || b.nan || c.nan) special_flags = 0;
        else if ((a.inf || b.inf) && c.inf && product_sign != c_sign) special_flags = 5'h10;
        else if (a.inf || b.inf) special_value = infinity(product_sign, is_double);
        else if (c.inf) special_value = infinity(c_sign, is_double);
        else special = 0;
        return {special,special_value,special_flags,sign,magnitude,scale};
    end
endfunction

    // State encoding matches the pipeline states of the monolithic FPU.
    typedef enum logic [4:0] {
        IDLE,
        ADD_PREP=5'd2, ADD_SCALE=5'd3, ADD_ALIGN=5'd4, ADD_SHIFT=5'd5, ADD_CMP=5'd6,
        ADD_SUM0=5'd7, ADD_SUM1=5'd8, ADD_SUM2=5'd9, ADD_SUM3=5'd10,
        ADD_SUM4=5'd11, ADD_SUM5=5'd12,
        MUL_PRODUCT=5'd13, MUL_TERM=5'd14, MUL_SHIFT=5'd15, MUL_ACC_LO=5'd16,
        MUL_ACC_HI=5'd17, MUL_DONE=5'd18,
        FMA_PRODUCT=5'd19, FMA_SPECIAL=5'd20, FMA_SCALE0=5'd21, FMA_SCALE1=5'd22,
        FMA_ALIGN_P=5'd23, FMA_ALIGN_C=5'd24, FMA_CMP=5'd25,
        FMA_SUM0=5'd26, FMA_SUM1=5'd27, FMA_SUM2=5'd28, FMA_SUM3=5'd29,
        FMA_SUM4=5'd30, FMA_SUM5=5'd31
    } state_t;
    state_t state;
    operand_t a_q,b_q,c_q;
    logic [1:0] class_q;
    logic d_q,neg_product_q,neg_c_q,subtract_q;
    logic [2:0] rm_q;

    // Same power-on operand the FPU decodes for its own operand registers.
    function automatic operand_t empty_operand();
        operand_t u;
        begin
            u='0; u.zero=1'b1; u.exponent=-1022;
            return u;
        end
    endfunction

    logic add_subtract,add_special,add_take_sub;
    logic [63:0] add_special_value,add_b_raw;
    logic [255:0] add_mag_a_q,add_mag_b_q;
    logic add_special_q_comb;
    logic [63:0] add_special_value_q_comb;
    logic [4:0] add_special_flags_q_comb,add_special_flags;
    logic add_b_sign;
    logic signed [31:0] add_scale_a,add_scale_b,add_common_scale,
                        add_round_scale;
    logic signed [31:0] add_scale_a_q,add_scale_b_q,add_common_scale_q,
                        add_align_amt_a,add_align_amt_b;
    logic [31:0] add_shift_amt_a,add_shift_amt_b;
    logic [255:0] add_mag_a,add_mag_b,add_sum;
    // Carry-propagating segment adders: _lo is 129 bits so that the carry into
    // bit 128 is available, and every following segment carries its incoming
    // carry/borrow in its own top bit.
    logic [128:0] add_sum_lo;
    logic [64:0]  add_seg64;
    logic [32:0]  add_seg32;
    logic [16:0]  add_seg16;
    logic [8:0]   add_seg8a,add_seg8b;
    logic add_sum_carry_q;
    logic [1:0] add_sum_sel,add_sum_sel_q;
    logic add_sum_sign,add_sum_sign_q;
    logic add_eq_sign_q,add_sign_a_q,add_sign_b_q,add_zero_magnitude;

    logic [105:0] mul_accum,fma_product_value;
    logic [53:0]  mul_low_sum;
    logic mul_carry_q;
    logic [31:0] mul_term,mul_term_q;
    logic [127:0] mul_term_shifted;
    logic [105:0] mul_term_shifted_q;
    logic [52:0] mul_term_shifted_lo,mul_term_shifted_hi,mul_term_hi_q;
    logic [1:0] mul_a_index,mul_b_index;
    logic mul_fma;
    integer mul_shift;
    logic mul_special_q_comb;
    logic [63:0] mul_special_value_q_comb;
    logic [4:0] mul_special_flags_q_comb;
    logic mul_sign,fma_product_sign;
    logic signed [31:0] mul_scale,fma_product_scale,fma_c_scale,
                        fma_common_scale,fma_round_scale;
    logic signed [31:0] fma_product_scale_q,fma_c_scale_q,
                        fma_common_scale_q,fma_round_scale_q,
                        fma_align_amt_p,fma_align_amt_c;
    logic [31:0] fma_shift_amt_p,fma_shift_amt_c;
    logic fma_c_sign;
    logic [255:0] fma_product_mag,fma_c_mag,fma_sum;
    logic [255:0] fma_product_aligned,fma_c_aligned;
    // Same carry-propagating segment scheme as the add/sub path.
    logic [128:0] fma_sum_lo;
    logic [64:0]  fma_seg64;
    logic [32:0]  fma_seg32;
    logic [16:0]  fma_seg16;
    logic [8:0]   fma_seg8a,fma_seg8b;
    logic fma_sum_carry_q;
    logic fma_sum_sign,fma_sum_take_sub,fma_product_sign_q,fma_c_sign_q;
    logic [1:0] fma_sum_sel_q;
    logic fma_sum_q_eq_zero;
    logic fma_special_q_comb;
    logic [63:0] fma_special_value_q_comb;
    logic [4:0] fma_special_flags_q_comb;

    assign req_ready=state==IDLE;
    assign resp_valid=(state==ADD_SUM5) ||
                      (state==MUL_DONE && !mul_fma) ||
                      (state==FMA_SUM5) ||
                      (state==ADD_PREP && add_special_q_comb) ||
                      (state==MUL_PRODUCT && mul_special_q_comb) ||
                      (state==FMA_PRODUCT && fma_special_q_comb);
    // The result is assembled from the pipeline registers in the cycle the
    // producing state is entered, which keeps the FPU's latency unchanged.
    always_comb begin
        resp_result='0;
        if (state==ADD_SUM5)
            resp_result={1'b0,64'd0,5'd0,add_sum_sign,add_sum,add_round_scale};
        else if (state==MUL_DONE)
            resp_result={1'b0,64'd0,5'd0,mul_sign,{150'd0,mul_accum},mul_scale};
        else if (state==FMA_SUM5)
            resp_result={1'b0,64'd0,5'd0,fma_sum_sign,fma_sum,
                          fma_round_scale_q};
        else if (state==ADD_PREP)
            resp_result={1'b1,add_special_value_q_comb,
                          add_special_flags_q_comb,1'b0,256'd0,32'sd0};
        else if (state==MUL_PRODUCT)
            resp_result={mul_special_q_comb,mul_special_value_q_comb,
                          mul_special_flags_q_comb,mul_sign,256'd0,mul_scale};
        else if (state==FMA_PRODUCT)
            resp_result={1'b1,fma_special_value_q_comb,
                          fma_special_flags_q_comb,1'b0,256'd0,32'sd0};
    end

    always_comb begin
        add_b_sign=b_q.sign^subtract_q;
        // Only a_q real subtraction negates the second operand: the b_q==0
        // passthrough below must return the operand unchanged for adds.
        add_b_raw=b_q.raw^(subtract_q ?
                         (d_q ? 64'h8000_0000_0000_0000 :
                              64'h0000_0000_8000_0000) : 64'd0);
        add_scale_a=a_q.exponent-(d_q?52:23);
        add_scale_b=b_q.exponent-(d_q?52:23);
        add_common_scale=add_scale_a>=add_scale_b ? add_scale_a : add_scale_b;
        add_round_scale=add_common_scale-128;
    end

    always_comb begin
        add_special_q_comb=0; add_special_value_q_comb=0;
        add_special_flags_q_comb=0;
        if (a_q.nan || b_q.nan) begin
            add_special_value_q_comb=d_q ? 64'h7ff8_0000_0000_0000 :
                                         64'hffff_ffff_7fc0_0000;
            add_special_flags_q_comb=(a_q.snan || b_q.snan) ? 5'b10000 : 0;
            add_special_q_comb=1;
        end else if (a_q.inf && b_q.inf && a_q.sign!=add_b_sign) begin
            add_special_value_q_comb=d_q ? 64'h7ff8_0000_0000_0000 :
                                         64'hffff_ffff_7fc0_0000;
            add_special_flags_q_comb=5'b10000; add_special_q_comb=1;
        end else if (a_q.inf) begin
            add_special_value_q_comb=infinity(a_q.sign,d_q); add_special_q_comb=1;
        end else if (b_q.inf) begin
            add_special_value_q_comb=infinity(add_b_sign,d_q);
            add_special_q_comb=1;
        end else if (a_q.zero && b_q.zero) begin
            add_special_value_q_comb=signed_zero(
                a_q.sign==add_b_sign ? a_q.sign : rm_q==2,d_q);
            add_special_q_comb=1;
        end else if (a_q.zero) begin
            add_special_value_q_comb=d_q ? add_b_raw :
                {32'hffff_ffff,add_b_raw[31:0]};
            add_special_q_comb=1;
        end else if (b_q.zero) begin
            add_special_value_q_comb=d_q ? a_q.raw :
                {32'hffff_ffff,a_q.raw[31:0]};
            add_special_q_comb=1;
        end
    end

    always_comb begin
        add_shift_amt_a=(add_align_amt_a>=0) ? add_align_amt_a : 0;
        add_shift_amt_b=(add_align_amt_b>=0) ? add_align_amt_b : 0;
        add_mag_a=right_jam({75'd0,a_q.sig,128'd0},add_shift_amt_a);
        add_mag_b=right_jam({75'd0,b_q.sig,128'd0},add_shift_amt_b);
    end

    // Compare/op-select from the aligned operands, then sign fix-up after the
    // subtract magnitude settles; the 256-bit add/sub itself runs downstream.
    always_comb begin
        if (a_q.sign==add_b_sign) begin
            add_sum_sel=2'd0;
        end else if (add_mag_a_q>=add_mag_b_q) begin
            add_sum_sel=2'd1;
        end else begin
            add_sum_sel=2'd2;
        end
        // Two's-complement form so that a_q single carry chain works for both
        // addition and subtraction; the carry reaches the upper segments from
        // the dedicated carry register.
        unique case (add_sum_sel_q)
            2'd0: begin
                add_sum_lo={1'b0,add_mag_a_q[127:0]}+{1'b0,add_mag_b_q[127:0]};
            end
            2'd1: begin
                add_sum_lo={1'b0,add_mag_a_q[127:0]}+{1'b0,~add_mag_b_q[127:0]}+129'd1;
            end
            default: begin
                add_sum_lo={1'b0,add_mag_b_q[127:0]}+{1'b0,~add_mag_a_q[127:0]}+129'd1;
            end
        endcase
        add_sum_sign=add_sum_sign_q;
        if (add_zero_magnitude)
            add_sum_sign=add_eq_sign_q ? add_sign_a_q :
                         (add_sign_a_q==add_sign_b_q ? add_sign_a_q : rm_q==3'd2);
    end

    // Upper segments of the same add/subtract, one shallow group per state.
    always_comb begin
        unique case (add_sum_sel_q)
            2'd0: add_seg64={1'b0,add_mag_a_q[191:128]}+{1'b0,add_mag_b_q[191:128]}+{64'd0,add_sum_carry_q};
            2'd1: add_seg64={1'b0,add_mag_a_q[191:128]}+{1'b0,~add_mag_b_q[191:128]}+{64'd0,add_sum_carry_q};
            default: add_seg64={1'b0,add_mag_b_q[191:128]}+{1'b0,~add_mag_a_q[191:128]}+{64'd0,add_sum_carry_q};
        endcase
        unique case (add_sum_sel_q)
            2'd0: add_seg32={1'b0,add_mag_a_q[223:192]}+{1'b0,add_mag_b_q[223:192]}+{32'd0,add_seg64[64]};
            2'd1: add_seg32={1'b0,add_mag_a_q[223:192]}+{1'b0,~add_mag_b_q[223:192]}+{32'd0,add_seg64[64]};
            default: add_seg32={1'b0,add_mag_b_q[223:192]}+{1'b0,~add_mag_a_q[223:192]}+{32'd0,add_seg64[64]};
        endcase
    end

    always_comb begin
        unique case (add_sum_sel_q)
            2'd0: add_seg16={1'b0,add_mag_a_q[239:224]}+{1'b0,add_mag_b_q[239:224]}+{16'd0,add_sum_carry_q};
            2'd1: add_seg16={1'b0,add_mag_a_q[239:224]}+{1'b0,~add_mag_b_q[239:224]}+{16'd0,add_sum_carry_q};
            default: add_seg16={1'b0,add_mag_b_q[239:224]}+{1'b0,~add_mag_a_q[239:224]}+{16'd0,add_sum_carry_q};
        endcase
    end

    always_comb begin
        unique case (add_sum_sel_q)
            2'd0: add_seg8a={1'b0,add_mag_a_q[247:240]}+{1'b0,add_mag_b_q[247:240]}+{8'd0,add_sum_carry_q};
            2'd1: add_seg8a={1'b0,add_mag_a_q[247:240]}+{1'b0,~add_mag_b_q[247:240]}+{8'd0,add_sum_carry_q};
            default: add_seg8a={1'b0,add_mag_b_q[247:240]}+{1'b0,~add_mag_a_q[247:240]}+{8'd0,add_sum_carry_q};
        endcase
        unique case (add_sum_sel_q)
            2'd0: add_seg8b={1'b0,add_mag_a_q[255:248]}+{1'b0,add_mag_b_q[255:248]}+{8'd0,add_sum_carry_q};
            2'd1: add_seg8b={1'b0,add_mag_a_q[255:248]}+{1'b0,~add_mag_b_q[255:248]}+{8'd0,add_sum_carry_q};
            default: add_seg8b={1'b0,add_mag_b_q[255:248]}+{1'b0,~add_mag_a_q[255:248]}+{8'd0,add_sum_carry_q};
        endcase
    end

    always_comb begin
        add_zero_magnitude=(add_sum==256'd0);
    end
    always_comb begin
        mul_sign=a_q.sign^b_q.sign;
        mul_scale=a_q.exponent+b_q.exponent-(d_q?104:46);
        mul_special_q_comb=1; mul_special_value_q_comb=canonical_nan(d_q);
        mul_special_flags_q_comb=0;
        if (a_q.snan || b_q.snan) mul_special_flags_q_comb=5'h10;
        else if (a_q.nan || b_q.nan) mul_special_flags_q_comb=0;
        else if ((a_q.inf && b_q.zero) || (a_q.zero && b_q.inf))
            mul_special_flags_q_comb=5'h10;
        else if (a_q.inf || b_q.inf)
            mul_special_value_q_comb=infinity(mul_sign,d_q);
        else if (a_q.zero || b_q.zero)
            mul_special_value_q_comb=signed_zero(mul_sign,d_q);
        else mul_special_q_comb=0;
    end

    logic fma_special_ainf,fma_special_binf,fma_special_cinf;
    logic fma_special_a0,fma_special_b0,fma_special_c0;
    always_comb begin
        fma_product_sign=a_q.sign^b_q.sign^neg_product_q;
        fma_c_sign=c_q.sign^neg_c_q;
        fma_product_scale=a_q.exponent+b_q.exponent-(d_q?104:46);
        fma_c_scale=c_q.exponent-(d_q?52:23);
        fma_common_scale=fma_product_scale>=fma_c_scale ?
            fma_product_scale : fma_c_scale;
        fma_round_scale=fma_common_scale-128;
    end

    // Special-class checks gate every downstream FMA datapath; keep them
    // free of exponent arithmetic so decode fanout ends at this boundary.
    always_comb begin
        fma_special_ainf=a_q.inf; fma_special_binf=b_q.inf;
        fma_special_cinf=c_q.inf;
        fma_special_a0=a_q.zero; fma_special_b0=b_q.zero;
        fma_special_c0=c_q.zero;
    end

    always_comb begin
        fma_special_q_comb=1; fma_special_value_q_comb=canonical_nan(d_q);
        fma_special_flags_q_comb=0;
        if (a_q.snan || b_q.snan || c_q.snan ||
            (fma_special_ainf && fma_special_b0) ||
            (fma_special_a0 && fma_special_binf))
            fma_special_flags_q_comb=5'h10;
        else if (a_q.nan || b_q.nan || c_q.nan) fma_special_flags_q_comb=0;
        else if ((fma_special_ainf || fma_special_binf) && fma_special_cinf &&
                 fma_product_sign!=fma_c_sign)
            fma_special_flags_q_comb=5'h10;
        else if (fma_special_ainf || fma_special_binf)
            fma_special_value_q_comb=infinity(fma_product_sign,d_q);
        else if (fma_special_cinf)
            fma_special_value_q_comb=infinity(fma_c_sign,d_q);
        else fma_special_q_comb=0;
    end

    always_comb begin
        mul_term=sig_chunk(a_q.sig,mul_a_index)*
                 sig_chunk(b_q.sig,mul_b_index);
        mul_shift=16*{30'd0,mul_a_index}+16*{30'd0,mul_b_index};
        mul_term_shifted={96'd0,mul_term_q}<<mul_shift;
        mul_term_shifted_lo=mul_term_shifted[52:0];
        mul_term_shifted_hi=mul_term_shifted[105:53];
        // True carry out of the low 53-bit accumulation half; the upper half
        // adds it on the following step.
        mul_low_sum={1'b0,mul_accum[52:0]}+{1'b0,mul_term_shifted_lo};
    end
    always_comb begin
        fma_shift_amt_p=(fma_align_amt_p>=0) ? fma_align_amt_p : 0;
        fma_shift_amt_c=(fma_align_amt_c>=0) ? fma_align_amt_c : 0;
        fma_product_aligned=right_jam({22'd0,fma_product_value,128'd0},
                                      fma_shift_amt_p);
        fma_c_aligned=right_jam({75'd0,c_q.sig,128'd0},
                                fma_shift_amt_c);
    end

    // Op-select from the aligned operands; the 256-bit add/sub runs downstream.
    always_comb begin
        if (fma_product_sign_q==fma_c_sign_q) begin
            fma_sum_take_sub=1'b0;
        end else if (fma_product_mag>=fma_c_mag) begin
            fma_sum_take_sub=1'b1;
        end else begin
            fma_sum_take_sub=1'b1;
        end
        fma_sum_sign=(fma_sum_sel_q==2'd2) ? fma_c_sign_q :
            fma_product_sign_q;
        if (fma_sum_q_eq_zero)
            fma_sum_sign=(fma_product_sign_q==fma_c_sign_q) ?
                fma_product_sign_q : rm_q==3'd2;
    end

    // Upper FMA sum segments, carrying into the next one exactly like the
    // add/subtract path above.
    always_comb begin
        unique case (fma_sum_sel_q)
            2'd0: fma_sum_lo={1'b0,fma_product_mag[127:0]}+{1'b0,fma_c_mag[127:0]};
            2'd1: fma_sum_lo={1'b0,fma_product_mag[127:0]}+{1'b0,~fma_c_mag[127:0]}+129'd1;
            default: fma_sum_lo={1'b0,fma_c_mag[127:0]}+{1'b0,~fma_product_mag[127:0]}+129'd1;
        endcase
    end

    always_comb begin
        unique case (fma_sum_sel_q)
            2'd0: fma_seg64={1'b0,fma_product_mag[191:128]}+{1'b0,fma_c_mag[191:128]}+{64'd0,fma_sum_carry_q};
            2'd1: fma_seg64={1'b0,fma_product_mag[191:128]}+{1'b0,~fma_c_mag[191:128]}+{64'd0,fma_sum_carry_q};
            default: fma_seg64={1'b0,fma_c_mag[191:128]}+{1'b0,~fma_product_mag[191:128]}+{64'd0,fma_sum_carry_q};
        endcase
        unique case (fma_sum_sel_q)
            2'd0: fma_seg32={1'b0,fma_product_mag[223:192]}+{1'b0,fma_c_mag[223:192]}+{32'd0,fma_seg64[64]};
            2'd1: fma_seg32={1'b0,fma_product_mag[223:192]}+{1'b0,~fma_c_mag[223:192]}+{32'd0,fma_seg64[64]};
            default: fma_seg32={1'b0,fma_c_mag[223:192]}+{1'b0,~fma_product_mag[223:192]}+{32'd0,fma_seg64[64]};
        endcase
    end

    always_comb begin
        unique case (fma_sum_sel_q)
            2'd0: fma_seg16={1'b0,fma_product_mag[239:224]}+{1'b0,fma_c_mag[239:224]}+{16'd0,fma_sum_carry_q};
            2'd1: fma_seg16={1'b0,fma_product_mag[239:224]}+{1'b0,~fma_c_mag[239:224]}+{16'd0,fma_sum_carry_q};
            default: fma_seg16={1'b0,fma_c_mag[239:224]}+{1'b0,~fma_product_mag[239:224]}+{16'd0,fma_sum_carry_q};
        endcase
    end

    always_comb begin
        unique case (fma_sum_sel_q)
            2'd0: fma_seg8a={1'b0,fma_product_mag[247:240]}+{1'b0,fma_c_mag[247:240]}+{8'd0,fma_sum_carry_q};
            2'd1: fma_seg8a={1'b0,fma_product_mag[247:240]}+{1'b0,~fma_c_mag[247:240]}+{8'd0,fma_sum_carry_q};
            default: fma_seg8a={1'b0,fma_c_mag[247:240]}+{1'b0,~fma_product_mag[247:240]}+{8'd0,fma_sum_carry_q};
        endcase
        unique case (fma_sum_sel_q)
            2'd0: fma_seg8b={1'b0,fma_product_mag[255:248]}+{1'b0,fma_c_mag[255:248]}+{8'd0,fma_sum_carry_q};
            2'd1: fma_seg8b={1'b0,fma_product_mag[255:248]}+{1'b0,~fma_c_mag[255:248]}+{8'd0,fma_sum_carry_q};
            default: fma_seg8b={1'b0,fma_c_mag[255:248]}+{1'b0,~fma_product_mag[255:248]}+{8'd0,fma_sum_carry_q};
        endcase
    end

    always_ff @(posedge clk) begin
        if (!rstn) begin
            state<=IDLE;
            a_q<=empty_operand();
            b_q<=empty_operand();
            c_q<=empty_operand();
            class_q<=0; d_q<=0; rm_q<=0;
            neg_product_q<=0; neg_c_q<=0; subtract_q<=0;
            add_mag_a_q<=0; add_mag_b_q<=0;
            mul_accum<=0; mul_a_index<=0; mul_b_index<=0; mul_fma<=0;
            mul_term_q<=0; mul_term_shifted_q<=0;
            fma_product_value<=0; fma_product_mag<=0; fma_c_mag<=0;
        end else case (state)
            IDLE: if (req_valid) begin
                a_q<=operand_t'(req_a);
                b_q<=operand_t'(req_b);
                c_q<=operand_t'(req_c);
                class_q<=req_class;
                d_q<=req_d;
                rm_q<=req_rm;
                neg_product_q<=req_neg_product;
                neg_c_q<=req_neg_c;
                subtract_q<=req_class==CLASS_SUB;
                if (req_class==CLASS_MUL) state<=MUL_PRODUCT;
                else if (req_class==CLASS_FUSED) state<=FMA_PRODUCT;
                else state<=ADD_PREP;
            end
            ADD_PREP: begin
                if (add_special_q_comb) begin
                    // Response is presented combinationally this cycle.
                    if (resp_ready) state<=IDLE;
                end else begin
                    add_scale_a_q<=add_scale_a;
                    add_scale_b_q<=add_scale_b;
                    state<=ADD_SCALE;
                end
            end
            ADD_SCALE: begin
                add_common_scale_q<=add_common_scale;
                state<=ADD_ALIGN;
            end
            ADD_ALIGN: begin
                add_align_amt_a<=add_common_scale_q-add_scale_a_q;
                add_align_amt_b<=add_common_scale_q-add_scale_b_q;
                state<=ADD_SHIFT;
            end
            ADD_SHIFT: begin
                add_mag_a_q<=add_mag_a;
                add_mag_b_q<=add_mag_b;
                state<=ADD_CMP;
            end
            ADD_CMP: begin
                add_eq_sign_q<=a_q.sign==add_b_sign;
                add_sign_a_q<=a_q.sign;
                add_sign_b_q<=add_b_sign;
                add_sum_sel_q<=add_sum_sel;
                if (add_sum_sel==2'd0) add_sum_sign_q<=a_q.sign;
                else if (add_sum_sel==2'd1) add_sum_sign_q<=a_q.sign;
                else add_sum_sign_q<=add_b_sign;
                state<=ADD_SUM0;
            end
            ADD_SUM0: begin
                {add_sum_carry_q,add_sum[127:0]}<=add_sum_lo;
                state<=ADD_SUM1;
            end
            ADD_SUM1: begin
                add_sum[191:128]<=add_seg64[63:0];
                add_sum[223:192]<=add_seg32[31:0];
                add_sum_carry_q<=add_seg32[32];
                state<=ADD_SUM2;
            end
            ADD_SUM2: begin
                add_sum[239:224]<=add_seg16[15:0];
                add_sum_carry_q<=add_seg16[16];
                state<=ADD_SUM3;
            end
            ADD_SUM3: begin
                add_sum[247:240]<=add_seg8a[7:0];
                add_sum_carry_q<=add_seg8a[8];
                state<=ADD_SUM4;
            end
            ADD_SUM4: begin
                // The carry out of bit 255 is dropped, as in the reference.
                add_sum[255:248]<=add_seg8b[7:0];
                state<=ADD_SUM5;
            end
            ADD_SUM5: begin
                if (resp_ready) state<=IDLE;
            end
            MUL_PRODUCT: begin
                mul_fma<=0;
                mul_accum<=0;
                mul_a_index<=0;
                mul_b_index<=0;
                if (mul_special_q_comb) begin
                    if (resp_ready) state<=IDLE;
                end else
                    state<=MUL_TERM;
            end
            MUL_TERM: begin
                mul_term_q<=mul_term;
                state<=MUL_SHIFT;
            end
            MUL_SHIFT: begin
                mul_term_shifted_q<=mul_term_shifted[105:0];
                mul_term_hi_q<=mul_term_shifted_hi;
                state<=MUL_ACC_LO;
            end
            MUL_ACC_LO: begin
                mul_accum[52:0]<=mul_low_sum[52:0];
                mul_carry_q<=mul_low_sum[53];
                state<=MUL_ACC_HI;
            end
            MUL_ACC_HI: begin
                if (mul_carry_q)
                    mul_accum[105:53]<=mul_accum[105:53]+mul_term_hi_q+1'b1;
                else
                    mul_accum[105:53]<=mul_accum[105:53]+mul_term_hi_q;
                if (mul_a_index==2'd3 && mul_b_index==2'd3) begin
                    state<=MUL_DONE;
                end else if (mul_b_index!=2'd3) begin
                    state<=MUL_TERM;
                    mul_b_index<=mul_b_index+1'b1;
                end else begin
                    state<=MUL_TERM;
                    mul_b_index<=0;
                    mul_a_index<=mul_a_index+1'b1;
                end
            end
            MUL_DONE: begin
                if (mul_fma) begin
                    fma_product_value<=mul_accum;
                    state<=FMA_SPECIAL;
                end else if (resp_ready)
                    state<=IDLE;
            end
            FMA_PRODUCT: begin
                mul_fma<=1;
                mul_accum<=0;
                mul_a_index<=0;
                mul_b_index<=0;
                if (fma_special_q_comb) begin
                    if (resp_ready) state<=IDLE;
                end else
                    state<=MUL_TERM;
            end
            // The product register value is only consumed from FMA_SPECIAL
            // onward, so the class check never chains into exponent math.
            FMA_SPECIAL: begin
                fma_product_scale_q<=fma_product_scale;
                fma_c_scale_q<=fma_c_scale;
                fma_product_sign_q<=fma_product_sign;
                fma_c_sign_q<=fma_c_sign;
                fma_round_scale_q<=fma_round_scale;
                state<=FMA_SCALE0;
            end
            FMA_SCALE0: begin
                fma_common_scale_q<=fma_common_scale;
                state<=FMA_SCALE1;
            end
            FMA_SCALE1: begin
                fma_align_amt_p<=fma_common_scale_q-fma_product_scale_q;
                fma_align_amt_c<=fma_common_scale_q-fma_c_scale_q;
                state<=FMA_ALIGN_P;
            end
            FMA_ALIGN_P: begin
                fma_product_mag<=fma_product_aligned;
                state<=FMA_ALIGN_C;
            end
            FMA_ALIGN_C: begin
                fma_c_mag<=fma_c_aligned;
                state<=FMA_CMP;
            end
            FMA_CMP: begin
                if (fma_product_sign_q==fma_c_sign_q)
                    fma_sum_sel_q<=2'd0;
                else if (fma_product_mag>=fma_c_mag)
                    fma_sum_sel_q<=2'd1;
                else
                    fma_sum_sel_q<=2'd2;
                state<=FMA_SUM0;
            end
            FMA_SUM0: begin
                {fma_sum_carry_q,fma_sum[127:0]}<=fma_sum_lo;
                fma_sum_q_eq_zero<=fma_product_mag==fma_c_mag;
                state<=FMA_SUM1;
            end
            FMA_SUM1: begin
                fma_sum[191:128]<=fma_seg64[63:0];
                fma_sum[223:192]<=fma_seg32[31:0];
                fma_sum_carry_q<=fma_seg32[32];
                state<=FMA_SUM2;
            end
            FMA_SUM2: begin
                fma_sum[239:224]<=fma_seg16[15:0];
                fma_sum_carry_q<=fma_seg16[16];
                state<=FMA_SUM3;
            end
            FMA_SUM3: begin
                fma_sum[247:240]<=fma_seg8a[7:0];
                fma_sum_carry_q<=fma_seg8a[8];
                state<=FMA_SUM4;
            end
            FMA_SUM4: begin
                // The carry out of bit 255 is dropped, as in the reference.
                fma_sum[255:248]<=fma_seg8b[7:0];
                state<=FMA_SUM5;
            end
            FMA_SUM5: begin
                if (resp_ready) state<=IDLE;
            end
            default: state<=IDLE;
        endcase
    end
endmodule
