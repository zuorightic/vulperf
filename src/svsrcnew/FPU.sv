// Single in-flight RV64FD unit. Stage boundaries follow FPU.hpp.
// Operand unpacking and the shared normalize/round/encode path live here;
// the FADD/FSUB, FMUL and fused multiply-add pipeline is FPUArithmetic.
// sn_valid is the consumer's request; sn_ready indicates a stored result.
module FPU (
    input logic clk,rstn,s1_valid,
    output logic s1_ready,
    input logic [31:0] s1_inst,
    input logic [63:0] s1_rs1,s1_rs2,s1_rs3,
    input logic [7:0] s1_frm,
    input logic sn_valid,
    output logic sn_ready,busy,
    output logic [63:0] sn_result,
    output logic [4:0] sn_fflags
);
// Module-local combinational functions; all pipeline state lives below.
typedef struct packed {
    logic sign, zero, inf, nan, snan;
    logic signed [31:0] exponent;
    logic [52:0] sig;
    logic [63:0] raw;
} operand_t;

function automatic operand_t decode_operand(input logic [63:0] bits, input logic d);
    operand_t u;
    logic [63:0] raw;
    begin
        raw = bits;
        if (!d && bits[63:32] != 32'hffffffff) raw = 64'h000000007fc00000;
        u = '0;
        u.raw = d ? raw : {32'd0,raw[31:0]};
        if (d) begin
            u.sign = raw[63];
            u.zero = raw[62:0] == 0;
            u.inf = raw[62:0] == 63'h7ff0000000000000;
            u.nan = (&raw[62:52]) && (|raw[51:0]);
            u.snan = u.nan && !raw[51];
            u.exponent = raw[62:52] == 0 ? -1022 : int'({1'b0,raw[62:52]}) - 1023;
            u.sig = {raw[62:52] != 0, raw[51:0]};
        end else begin
            u.sign = raw[31];
            u.zero = raw[30:0] == 0;
            u.inf = raw[30:0] == 31'h7f800000;
            u.nan = (&raw[30:23]) && (|raw[22:0]);
            u.snan = u.nan && !raw[22];
            u.exponent = raw[30:23] == 0 ? -126 : int'({1'b0,raw[30:23]}) - 127;
            u.sig = {29'd0, raw[30:23] != 0, raw[22:0]};
        end
        return u;
    end
endfunction

function automatic logic [63:0] canonical_nan(input logic d);
    return d ? 64'h7ff8000000000000 : 64'hffffffff7fc00000;
endfunction
function automatic logic [63:0] infinity(input logic s, input logic d);
    return d ? {s,11'h7ff,52'd0} : {32'hffffffff,s,8'hff,23'd0};
endfunction
function automatic logic [63:0] signed_zero(input logic s, input logic d);
    return d ? {s,63'd0} : {32'hffffffff,s,31'd0};
endfunction

typedef struct packed { logic direct; logic [63:0] value; logic [4:0] flags; logic sign; logic [255:0] magnitude; logic signed [31:0] scale; } intermediate_t;

function automatic intermediate_t convert_calc(input operand_t a, input logic [7:0] operation,funct7,rs2_field, input logic [63:0] rs1, input logic is_double, input logic [2:0] rm);
    logic source_double, dest_double, sign, word_int, unsigned_int;
    logic [255:0] magnitude, integer_mag, signed_limit, unsigned_limit;
    logic signed [31:0] scale;
    logic [63:0] mask, int_bits, abs_bits, direct_value;
    logic [4:0] direct_flags;
    logic direct, invalid, inexact, guard_bit, sticky, increment;
    integer shift, width;

    begin
        dest_double = operation == 8'h08 ? funct7[0] : is_double;
        source_double = operation == 8'h08 ? !funct7[0] : is_double;
        word_int = rs2_field == 0 || rs2_field == 1;
        unsigned_int = rs2_field == 1 || rs2_field == 3;
        width = word_int ? 32 : 64;
        mask = word_int ? 64'hffffffff : '1;
        int_bits = rs1 & mask;
        sign = a.sign;
        abs_bits = 0;
        magnitude = {203'd0,a.sig};
        scale = a.exponent - (source_double ? 52 : 23);
        direct = 1;
        direct_value = canonical_nan(is_double);
        direct_flags = 5'h10;
        integer_mag = 0;
        signed_limit = 256'd1 << (width-1);
        unsigned_limit = (256'd1 << width)-1;
        invalid = a.nan || a.inf;
        inexact = 0; guard_bit = 0; sticky = 0; increment = 0; shift = 0;
        case (operation)
            8'h08: begin
                direct_value = canonical_nan(dest_double);
                direct_flags = a.snan ? 5'h10 : 5'd0;
                if (a.nan) direct = 1;
                else if (a.inf) direct_value = infinity(a.sign,dest_double);
                else if (a.zero) direct_value = signed_zero(a.sign,dest_double);
                else direct = 0;
            end
            8'h1a: begin
                sign = !unsigned_int && (word_int ? int_bits[31] : int_bits[63]);
                abs_bits = sign ? ((64'd0-int_bits)&mask) : int_bits;
                magnitude = {192'd0,abs_bits};
                scale = 0;
                direct = 0;
            end
            8'h18: begin
                if (!invalid && !a.zero) begin
                    if (scale >= 256) invalid = 1;
                    else if (scale >= 0) integer_mag = magnitude << scale;
                    else begin
                        shift = -scale;
                        integer_mag = shift < 256 ? magnitude >> shift : 256'd0;
                        if (shift <= 256) guard_bit = magnitude[shift-1];
                        sticky = shift > 256 ? |magnitude : |(magnitude << (257-shift));
                        inexact = guard_bit || sticky;
                        increment = (rm==0 && guard_bit && (sticky || integer_mag[0])) ||
                                    (rm==2 && sign && inexact) || (rm==3 && !sign && inexact) ||
                                    (rm==4 && guard_bit);
                        if (increment) integer_mag = integer_mag + 1'b1;
                    end
                end
                if (unsigned_int) begin
                    if ((sign && |integer_mag) || integer_mag > unsigned_limit) invalid = 1;
                end else if ((!sign && integer_mag >= signed_limit) ||
                             (sign && integer_mag > signed_limit)) invalid = 1;
                if (invalid) begin
                    if (unsigned_int) direct_value = sign && !a.nan ? 64'd0 : mask;
                    else if (sign && !a.nan) direct_value = word_int ? 64'h80000000 : 64'h8000000000000000;
                    else direct_value = word_int ? 64'h7fffffff : 64'h7fffffffffffffff;
                end else direct_value = sign ? 64'd0-integer_mag[63:0] : integer_mag[63:0];
                if (word_int) direct_value = {{32{direct_value[31]}},direct_value[31:0]};
                direct_flags = invalid ? 5'h10 : {4'd0,inexact};
            end
            default: begin end
        endcase
        return {direct,direct_value,direct_flags,sign,magnitude,scale};
    end
endfunction

function automatic intermediate_t misc_calc(input operand_t a,b, input logic [7:0] operation,funct3, input logic [63:0] rs1, input logic is_double);
    logic [63:0] raw_a,raw_b,sign_mask,mag_a,mag_b;
    logic lt,eq,chosen_sign;
    integer class_bit;
    logic [63:0] result;
    logic [4:0] flags;
    begin
        raw_a = a.raw; raw_b = b.raw;
        sign_mask = is_double ? 64'h8000000000000000 : 64'h80000000;
        mag_a = raw_a & ~sign_mask; mag_b = raw_b & ~sign_mask;
        eq = (a.zero && b.zero) || raw_a==raw_b;
        lt = !(a.zero && b.zero) && (a.sign!=b.sign ? a.sign :
                                                   a.sign ? mag_a>mag_b : mag_a<mag_b);
        chosen_sign = funct3==0 ? b.sign : funct3==1 ? !b.sign : a.sign^b.sign;
        if (a.inf) class_bit = a.sign ? 0 : 7;
        else if (a.nan) class_bit = a.snan ? 8 : 9;
        else if (a.zero) class_bit = a.sign ? 3 : 4;
        else if (is_double ? raw_a[62:52]==0 : raw_a[30:23]==0) class_bit = a.sign ? 2 : 5;
        else class_bit = a.sign ? 1 : 6;
        result = canonical_nan(is_double); flags = 5'h10;
        case(operation)
            8'h04: begin
                result = mag_a | (chosen_sign ? sign_mask : 64'd0);
                if (!is_double) result[63:32] = '1;
                flags = 0;
            end
            8'h05: begin
                flags = a.snan || b.snan ? 5'h10 : 5'd0;
                if (a.nan && b.nan) result = canonical_nan(is_double);
                else if (a.nan) result = raw_b;
                else if (b.nan) result = raw_a;
                else if (a.zero && b.zero)
                    result = signed_zero(funct3==1 ? a.sign&&b.sign : a.sign||b.sign,is_double);
                else result = (funct3==1 ? !lt && !eq : lt) ? raw_a : raw_b;
                if (!is_double) result[63:32] = '1;
            end
            8'h14: begin
                if (a.nan || b.nan) begin
                    result = 0; flags = funct3!=2 || a.snan || b.snan ? 5'h10 : 5'd0;
                end else begin
                    result = {63'd0,funct3==2 ? eq : funct3==1 ? lt : lt||eq}; flags = 0;
                end
            end
            8'h1c: begin
                result = funct3==1 ? 64'd1 << class_bit :
                         is_double ? rs1 : {{32{rs1[31]}},rs1[31:0]}; flags = 0;
            end
            8'h1e: begin result = is_double ? rs1 : {32'hffffffff,rs1[31:0]}; flags = 0; end
            default: begin end
        endcase
        return {1'b1,result,flags,1'b0,256'd0,32'sd0};
    end
endfunction

function automatic logic [68:0] pack_calc(input logic sign, input logic [255:0] magnitude, input logic signed [31:0] scale, input logic is_double, input logic [2:0] rm);
logic [63:0] value;
logic [4:0] flags;
    localparam logic [2:0] RNE=0, RDN=2, RUP=3, RMM=4;
    integer i;
    integer msb, precision, fraction_bits, emin, emax, bias;
    integer signed exponent, target_scale, signed_shift, shift;
    logic [255:0] rounded, shifted;
    logic guard_bit, sticky, inexact, increment, normal;
    logic [63:0] fraction, packed_value;
    logic [10:0] double_exp;
    logic [7:0] single_exp;

    begin
        precision = is_double ? 53 : 24;
        fraction_bits = precision - 1;
        emin = is_double ? -1022 : -126;
        emax = is_double ? 1023 : 127;
        bias = is_double ? 1023 : 127;
        value = is_double ? {sign,63'd0} : {32'hffff_ffff,sign,31'd0};
        flags = 0;
        msb = 0;
        exponent = 0; target_scale = 0; signed_shift = 0; shift = 0;
        shifted = 0; rounded = 0; guard_bit = 0; sticky = 0;
        inexact = 0; increment = 0; normal = 0; fraction = 0; packed_value = 0;
        double_exp = 0; single_exp = 0;
        for (i=255; i>=0; i=i-1) if (magnitude[i] && msb==0) msb=i;
        if (magnitude != 0) begin
            exponent = scale + msb;
            target_scale = (exponent >= emin) ? exponent-fraction_bits : emin-fraction_bits;
            signed_shift = target_scale-scale;
            shifted = magnitude;
            if (signed_shift < 0) begin
                shifted = magnitude << (-signed_shift);
                signed_shift = 0;
            end
            shift = signed_shift;
            rounded = (shift < 256) ? shifted >> shift : 0;
            guard_bit = 0; sticky = 0;
            if (shift != 0) begin
                if (shift <= 256) guard_bit = shifted[shift-1];
                for (i=0; i<256; i=i+1) if (i < shift-1 && shifted[i]) sticky = 1;
            end
            inexact = guard_bit | sticky;
            increment = (rm==RNE && guard_bit && (sticky || rounded[0])) ||
                        (rm==RDN && sign && inexact) ||
                        (rm==RUP && !sign && inexact) || (rm==RMM && guard_bit);
            if (increment) rounded = rounded + 1'b1;
            if (rounded[precision]) begin rounded = rounded >> 1; exponent = exponent + 1; end
            if (exponent > emax) begin
                flags = 5'b00101; // OF|NX
                if (rm==RNE || rm==RMM || (rm==RUP&&!sign) || (rm==RDN&&sign))
                    value = is_double ? {sign,11'h7ff,52'd0} : {32'hffff_ffff,sign,8'hff,23'd0};
                else
                    value = is_double ? {sign,11'h7fe,52'hf_ffff_ffff_ffff} : {32'hffff_ffff,sign,8'hfe,23'h7fffff};
            end else begin
                normal = rounded[fraction_bits];
                flags[0] = inexact;
                flags[1] = !normal && inexact;
                if (is_double) begin
                    fraction = {12'd0,rounded[51:0]};
                    double_exp = normal ? 11'(((exponent < emin) ? emin : exponent)+bias) : 11'd0;
                    packed_value = {sign, double_exp, fraction[51:0]};
                end else begin
                    fraction = {41'd0,rounded[22:0]};
                    single_exp = normal ? 8'(((exponent < emin) ? emin : exponent)+bias) : 8'd0;
                    packed_value = {32'hffff_ffff,sign,single_exp,fraction[22:0]};
                end
                value = packed_value;
            end
        end
        return {flags,value};
    end
endfunction

    // State encoding: the arithmetic pipeline states now live in
    // FPUArithmetic.  ARITH_WAIT reuses the freed encoding of the first of
    // them so the remaining states keep their previous values.
    typedef enum logic [6:0] {
        IDLE=7'd0, COMPUTE=7'd1, ARITH_WAIT=7'd2,
        CVT_PREP=7'd32, CVT_SHIFT=7'd33, CVT_GS=7'd34, CVT_RND=7'd35,
        CVT_RND_HI=7'd36, CVT_LIMIT=7'd37,
        DIV_PRESPEC0=7'd38, DIV_PRESPEC1=7'd39, DIV_START=7'd40,
        PACK_IN=7'd41, PACK_LOD=7'd42, PACK_EXP=7'd43,
        PACK_S0=7'd44, PACK_SHIFT=7'd45,
        PACK_SHIFT_1=7'd46, PACK_SHIFT_2=7'd47, PACK_SHIFT_4=7'd48,
        PACK_SHIFT_8=7'd49, PACK_SHIFT_16=7'd50, PACK_SHIFT_32=7'd51,
        PACK_SHIFT_64=7'd52, PACK_SHIFT_128=7'd53,
        PACK_S2=7'd54, PACK_S3=7'd55, PACK_S3_HIGH=7'd56, PACK_S4=7'd57,
        PACK_S5=7'd58, RESPONSE=7'd59, ITERATE=7'd60
    } state_t;
    state_t state;
    operand_t a,b,c;
    intermediate_t computed,misc_next;
    logic [31:0] inst;
    logic [63:0] x;
    logic d,input_d,input_fused;
    logic [2:0] rm;
    logic [7:0] input_rm,op,f7,f3;
    logic fused,divop,sqrtop,immediate,req_ready,iter_valid,iter_sign;
    logic [63:0] prepared,div_spec_value_q;
    logic [4:0] pf,div_spec_flags_q;
    logic div_spec_q;
    logic signed [31:0] prepare_scale,iter_scale;
    logic [255:0] iter_magnitude;
    logic prepare_sign;
    logic [68:0] packed_result;
    logic pack_direct;
    logic [63:0] pack_value;
    logic [4:0] pack_flags;
    logic pack_sign;
    logic signed [31:0] pack_scale;
    logic [255:0] pack_magnitude,pack_shifted,pack_rounded;
    logic signed [31:0] pack_exponent;
    logic pack_shift_right,pack_shift_wide,pack_shift_exact;
    logic [31:0] pack_shift_remaining;
    logic pack_guard,pack_inexact,pack_increment_q;
    logic [7:0] pack0_msb_q;
    logic signed [31:0] pack0_exponent_comb;
    logic signed [31:0] pack0_target_scale,pack0_target_scale_q;
    logic signed [31:0] pack0_signed_shift;
    integer pack_precision,pack_fraction_bits,pack_emin,pack_emax,pack_bias;
    logic pack_sticky_q;
    logic pack3_increment;
    logic [255:0] pack4_rounded;
    logic signed [31:0] pack4_exponent;
    logic pack5_normal;
    logic [63:0] pack5_value;
    logic [4:0] pack5_flags;
    logic [63:0] pack5_fraction,pack5_packed_value;
    logic [10:0] pack5_double_exp;
    logic [7:0] pack5_single_exp;

    // Arithmetic submodule: FADD/FSUB, FMUL and the fused multiply-add
    // family.  It owns the aligned add/subtract, the blocked 53x53 multiply
    // and the fused datapath; operand unpacking and the shared
    // normalize/round/encode path stay in this module.
    logic arith_class_valid,arith_ready,arith_resp_valid;
    logic [1:0] arith_class;
    logic [358:0] arith_resp_result;
    assign arith_class=fused ? 2'd3 : (op==2 ? 2'd2 : (op==1 ? 2'd1 : 2'd0));
    assign arith_class_valid=fused || op==0 || op==1 || op==2;

    logic cvt_source_double,cvt_dest_double,cvt_word_int,cvt_unsigned_int;
    logic cvt_prep_invalid,cvt_prep_direct,cvt_invalid,cvt_inexact,
          cvt_guard,cvt_sticky,cvt_increment;
    logic cvt_prep_sign,cvt_sign_q,cvt_increment_q;
    logic [63:0] cvt_int_bits,cvt_abs_bits,cvt_direct_value;
    logic [4:0] cvt_prep_direct_flags;
    logic [255:0] cvt_magnitude,cvt_integer_mag,
                  cvt_signed_limit,cvt_unsigned_limit;
    logic signed [31:0] cvt_scale,cvt_shift;
    logic [255:0] cvt_prep_magnitude;
    logic signed [31:0] cvt_prep_scale;
    logic cvt_limit_invalid;
    logic [63:0] cvt_final_value;
    logic [4:0] cvt_final_flags;
    logic signed [31:0] cvt_shift_comb;
    logic [31:0] cvt_shift_amt;
    logic [255:0] cvt_shifted_comb;
    logic cvt_guard_comb,cvt_sticky_comb,cvt_inexact_comb,
          cvt_increment_comb,cvt_carry_lo;
    logic [255:0] cvt_sticky_rev;
    integer cvt_width;
    assign busy=state!=IDLE;
    assign s1_ready=state==IDLE;
    assign sn_ready=state==RESPONSE;
    assign op={3'd0,inst[31:27]};
    assign f7={1'b0,inst[31:25]};
    assign f3={5'd0,inst[14:12]};
    assign fused=inst[6:0]==7'h43 || inst[6:0]==7'h47 || inst[6:0]==7'h4b || inst[6:0]==7'h4f;
    assign input_fused=s1_inst[6:0]==7'h43 || s1_inst[6:0]==7'h47 || s1_inst[6:0]==7'h4b || s1_inst[6:0]==7'h4f;
    assign input_d=input_fused ? s1_inst[26:25]==1 : s1_inst[25];
    assign input_rm=s1_inst[14:12]==7 ? s1_frm : {5'd0,s1_inst[14:12]};
    assign divop=inst[6:0]==7'h53 && op==3;
    assign sqrtop=inst[6:0]==7'h53 && op==11;
    // Same priority as FPUDivSqrtPrepare.hpp, including negative quiet NaNs.
    always_comb begin
        immediate=1; prepared=canonical_nan(d); pf=0;
        prepare_sign=sqrtop ? 1'b0 : a.sign^b.sign;
        prepare_scale=sqrtop ? a.exponent-(d?52:23) : a.exponent-b.exponent;
        if (sqrtop) begin
            if (a.snan) pf=16;
            else if (a.nan) pf=0;
            else if (a.sign && !a.zero) pf=16;
            else if (a.inf) prepared=infinity(0,d);
            else if (a.zero) prepared=signed_zero(a.sign,d);
            else immediate=0;
        end else begin
            if (a.snan || b.snan) pf=16;
            else if (a.nan || b.nan) pf=0;
            else if ((a.zero && b.zero) || (a.inf && b.inf)) pf=16;
            else if (a.inf) prepared=infinity(prepare_sign,d);
            else if (b.inf) prepared=signed_zero(prepare_sign,d);
            else if (b.zero) begin prepared=infinity(prepare_sign,d); pf=8; end
            else if (a.zero) prepared=signed_zero(prepare_sign,d);
            else immediate=0;
        end
    end
    FPDivSqrt iterative_divsqrt(.clk,.rstn,
        .req_valid(state==DIV_START && (divop||sqrtop) && !immediate),.req_ready,
        .req_sqrt(sqrtop),.req_sign(prepare_sign),.req_significand_a({11'd0,a.sig}),
        .req_significand_b({11'd0,b.sig}),.req_scale(prepare_scale),
        .resp_valid(iter_valid),.resp_ready(state==ITERATE),.resp_sign(iter_sign),
        .resp_magnitude(iter_magnitude),.resp_scale(iter_scale));

    // Stage 2 produces unrounded data. Only PACK invokes the shared packer.
    always_comb begin
        misc_next=misc_calc(a,b,op,f3,x,d);
    end

    always_comb begin
        cvt_source_double=op==8'h08 ? !f7[0] : d;
        cvt_dest_double=op==8'h08 ? f7[0] : d;
        cvt_word_int=inst[24:20]==0 || inst[24:20]==1;
        cvt_unsigned_int=inst[24:20]==1 || inst[24:20]==3;
        cvt_width=cvt_word_int ? 32 : 64;
        cvt_int_bits=x & (cvt_word_int ? 64'hffffffff : '1);
        cvt_prep_magnitude={203'd0,a.sig};
        cvt_prep_scale=a.exponent-(cvt_source_double?52:23);
        cvt_prep_invalid=a.nan || a.inf;
        cvt_prep_sign=a.sign;
        cvt_prep_direct=1;
        cvt_direct_value=canonical_nan(d);
        cvt_prep_direct_flags=5'h10;
        case (op)
            8'h08: begin
                cvt_direct_value=canonical_nan(cvt_dest_double);
                cvt_prep_direct_flags=a.snan ? 5'h10 : 0;
                if (a.nan) cvt_prep_direct=1;
                else if (a.inf) cvt_direct_value=infinity(a.sign,cvt_dest_double);
                else if (a.zero) cvt_direct_value=signed_zero(a.sign,cvt_dest_double);
                else cvt_prep_direct=0;
            end
            8'h1a: begin
                cvt_prep_direct=0;
                cvt_prep_sign=!(cvt_unsigned_int) &&
                    (cvt_word_int ? cvt_int_bits[31] : cvt_int_bits[63]) ?
                    1'b1 : 1'b0;
                cvt_abs_bits=cvt_prep_sign ?
                    ((64'd0-cvt_int_bits)&(cvt_word_int ? 64'hffffffff : '1)) :
                    cvt_int_bits;
                cvt_prep_magnitude={192'd0,cvt_abs_bits};
                cvt_prep_scale=0;
            end
            8'h18: begin
                cvt_prep_direct=0;
            end
            default: begin end
        endcase
    end

    always_comb begin
        cvt_shift_amt=(cvt_scale>=0) ? 32'd0 :
                       ((-cvt_scale)>=32'd256 ? 32'd256 :
                        32'(-cvt_scale));
        if (cvt_scale>=0) begin
            cvt_shifted_comb=cvt_magnitude << cvt_scale;
            cvt_shift_comb=0;
        end else begin
            cvt_shift_comb=-cvt_scale;
            cvt_shifted_comb=cvt_shift_comb<256 ?
                cvt_magnitude >> cvt_shift_amt : '0;
        end
    end

    always_comb begin
        cvt_carry_lo=cvt_increment_q && (cvt_integer_mag[31:0]==32'd0);
    end

    // Sticky uses the registered shift amount; the reversed shift itself is
    // another 256-bit barrel that gets its own cycle in CVT_GS.  The reversal
    // must be bit-wise (pure rewiring) so that the surviving bits are exactly
    // the magnitude bits below the guard bit of the single-cycle conversion.
    always_comb begin
        cvt_sticky_rev={<<1{cvt_magnitude}};
        cvt_sticky_comb=cvt_shift>256 ? |cvt_magnitude :
            (cvt_shift!=0 ? |(cvt_sticky_rev>>(257-cvt_shift)) : 1'b0);
    end

    always_comb begin
        cvt_guard_comb=(cvt_shift!=0 && cvt_shift<=256) ?
            cvt_magnitude[cvt_shift-1] : 1'b0;
    end

    always_comb begin
        cvt_inexact_comb=cvt_guard_comb | cvt_sticky_comb;
        cvt_increment_comb=(rm==0 && cvt_guard_comb &&
                       (cvt_sticky_comb || cvt_integer_mag[0])) ||
                      (rm==2 && a.sign && cvt_inexact_comb) ||
                      (rm==3 && !a.sign && cvt_inexact_comb) ||
                      (rm==4 && cvt_guard_comb);
    end

    always_comb begin
        cvt_signed_limit=256'd1 << (cvt_width-1);
        cvt_unsigned_limit=(256'd1 << cvt_width)-1;
        cvt_limit_invalid=cvt_invalid;
        if (cvt_unsigned_int) begin
            if ((a.sign && |cvt_integer_mag) ||
                cvt_integer_mag>cvt_unsigned_limit)
                cvt_limit_invalid=1;
        end else if ((!a.sign && cvt_integer_mag>=cvt_signed_limit) ||
                     (a.sign && cvt_integer_mag>cvt_signed_limit))
            cvt_limit_invalid=1;
    end
    // Final encoding: negative results are negated and then sign-extended for
    // the word cases, exactly as the single-cycle converter encoded them.
    always_comb begin
        if (cvt_limit_invalid) begin
            if (cvt_unsigned_int)
                cvt_final_value=a.sign && !a.nan ? 64'd0 :
                                (cvt_word_int ? 64'hffffffff : '1);
            else if (a.sign && !a.nan)
                cvt_final_value=cvt_word_int ? 64'h80000000 :
                                                64'h8000000000000000;
            else
                cvt_final_value=cvt_word_int ? 64'h7fffffff :
                                                64'h7fffffffffffffff;
        end else
            cvt_final_value=cvt_sign_q ? (64'd0-cvt_integer_mag[63:0]) :
                                         cvt_integer_mag[63:0];
        // Word results are sign-extended after the (possible) negation,
        // including the saturated encodings above.
        if (cvt_word_int)
            cvt_final_value={{32{cvt_final_value[31]}},cvt_final_value[31:0]};
        cvt_final_flags=cvt_limit_invalid ? 5'h10 : {4'd0,cvt_inexact};
    end

    function automatic logic [7:0] pack_highest_set_bit(
        input logic [255:0] value
    );
        logic [9:0] chunk_pos [0:15];
        logic [9:0] pair_pos [0:7];
        logic [9:0] quad_pos [0:3];
        logic [9:0] octet_pos [0:1];
        logic [9:0] selected_pos;
        begin
            for (int chunk_index=0; chunk_index<16; chunk_index++) begin
                chunk_pos[chunk_index]=10'd0;
                for (int bit_index=0; bit_index<16; bit_index++) begin
                    if (value[chunk_index*16+bit_index])
                        chunk_pos[chunk_index]={2'b01,
                            chunk_index[3:0],bit_index[3:0]};
                end
            end

            for (int pair_index=0; pair_index<8; pair_index++) begin
                if (chunk_pos[2*pair_index+1][8]) begin
                    pair_pos[pair_index]=chunk_pos[2*pair_index+1];
                end else begin
                    pair_pos[pair_index]=chunk_pos[2*pair_index];
                end
            end

            for (int quad_index=0; quad_index<4; quad_index++)
                quad_pos[quad_index]=pair_pos[2*quad_index+1][8] ?
                    pair_pos[2*quad_index+1] : pair_pos[2*quad_index];

            for (int octet_index=0; octet_index<2; octet_index++)
                octet_pos[octet_index]=quad_pos[2*octet_index+1][8] ?
                    quad_pos[2*octet_index+1] : quad_pos[2*octet_index];

            selected_pos=octet_pos[1][8] ? octet_pos[1] : octet_pos[0];
            pack_highest_set_bit=selected_pos[8] ? selected_pos[7:0] : 8'd0;
        end
    endfunction

    always_comb begin
        pack_precision=d ? 53 : 24;
        pack_fraction_bits=pack_precision-1;
        pack_emin=d ? -1022 : -126;
        pack_emax=d ? 1023 : 127;
        pack_bias=d ? 1023 : 127;
        pack0_exponent_comb=pack_scale+
                             $signed({24'd0,pack0_msb_q});
        pack0_target_scale=(pack_exponent>=pack_emin) ?
            pack_exponent-pack_fraction_bits : pack_emin-pack_fraction_bits;
        pack0_signed_shift=pack0_target_scale_q-pack_scale;
    end

    always_comb begin
        pack3_increment=(rm==0 && pack_guard &&
                         (pack_sticky_q || pack_rounded[0])) ||
                        (rm==2 && pack_sign &&
                         (pack_guard | pack_sticky_q)) ||
                        (rm==3 && !pack_sign &&
                         (pack_guard | pack_sticky_q)) ||
                        (rm==4 && pack_guard);
    end

    always_comb begin
        if (pack_rounded[pack_precision]) begin
            pack4_rounded=pack_rounded >> 1;
            pack4_exponent=pack_exponent+1;
        end else begin
            pack4_rounded=pack_rounded;
            pack4_exponent=pack_exponent;
        end
    end

    always_comb begin
        pack5_value=d ? {pack_sign,63'd0} :
                       {32'hffff_ffff,pack_sign,31'd0};
        pack5_flags=0;
        pack5_fraction=0;
        pack5_packed_value=0;
        pack5_double_exp=0;
        pack5_single_exp=0;
        pack5_normal=pack_rounded[pack_fraction_bits];
        pack5_flags[0]=pack_inexact;
        pack5_flags[1]=!pack5_normal && pack_inexact;
        if (pack_exponent>pack_emax) begin
            pack5_flags=5'b00101;
            if (rm==0 || rm==4 || (rm==3 && !pack_sign) ||
                (rm==2 && pack_sign))
                pack5_value=d ? {pack_sign,11'h7ff,52'd0} :
                                {32'hffff_ffff,pack_sign,8'hff,23'd0};
            else
                pack5_value=d ? {pack_sign,11'h7fe,52'hf_ffff_ffff_ffff} :
                                {32'hffff_ffff,pack_sign,8'hfe,23'h7fffff};
        end else if (d) begin
            pack5_fraction={12'd0,pack_rounded[51:0]};
            pack5_double_exp=pack5_normal ?
                11'(((pack_exponent<pack_emin) ? pack_emin :
                     pack_exponent)+pack_bias) : 11'd0;
            pack5_packed_value={pack_sign,pack5_double_exp,
                                pack5_fraction[51:0]};
            pack5_value=pack5_packed_value;
        end else begin
            pack5_fraction={41'd0,pack_rounded[22:0]};
            pack5_single_exp=pack5_normal ?
                8'(((pack_exponent<pack_emin) ? pack_emin :
                    pack_exponent)+pack_bias) : 8'd0;
            pack5_packed_value={32'hffff_ffff,pack_sign,pack5_single_exp,
                                pack5_fraction[22:0]};
            pack5_value=pack5_packed_value;
        end
    end

    always_comb begin
        if (pack_direct)
            packed_result={pack_flags,pack_value};
        else
            packed_result={pack5_flags,pack5_value};
    end
    FPUArithmetic arithmetic(.clk,.rstn,
        .req_valid(state==COMPUTE && arith_class_valid),
        .req_ready(arith_ready),
        .req_class(arith_class),
        .req_neg_product(inst[6:0]==7'h4b || inst[6:0]==7'h4f),
        .req_neg_c(inst[6:0]==7'h47 || inst[6:0]==7'h4f),
        .req_d(d),
        .req_rm(rm),
        .req_a(a),
        .req_b(b),
        .req_c(c),
        .resp_valid(arith_resp_valid),
        .resp_ready(state==ARITH_WAIT),
        .resp_result(arith_resp_result));

    always_ff @(posedge clk) begin
        if (!rstn) begin
            state<=IDLE; inst<=0; x<=0; d<=0; rm<=0;
            a<=decode_operand(0,1); b<=decode_operand(0,1); c<=decode_operand(0,1);
            computed<='0; sn_result<=0; sn_fflags<=0;
            cvt_magnitude<=0; cvt_scale<=0; cvt_integer_mag<=0;
            cvt_shift<=0; cvt_invalid<=0; cvt_guard<=0; cvt_sticky<=0;
            cvt_inexact<=0;
        end else case (state)
            IDLE: if (s1_valid) begin
                // Stage 1: decode/unpack, then register operands and controls.
                a<=decode_operand(s1_rs1,(!input_fused && s1_inst[31:27]==8) ? !input_d : input_d);
                b<=decode_operand(s1_rs2,input_d);
                c<=decode_operand(s1_rs3,input_d);
                inst<=s1_inst; x<=s1_rs1; d<=input_d;
                rm<=input_rm<=4 ? input_rm[2:0] : 3'd0;
                state<=COMPUTE;
            end
            COMPUTE: begin
                if (divop || sqrtop)
                    state<=DIV_PRESPEC0;
                else if (arith_class_valid) begin
                    // The request is presented this cycle; the wait state is
                    // entered once the submodule has accepted it.
                    if (arith_ready) state<=ARITH_WAIT;
                end
                else if (op==8 || op==24 || op==26)
                    state<=CVT_PREP;
                else begin
                    computed<=misc_next;
                    state<=PACK_IN;
                end
            end
            ARITH_WAIT: if (arith_resp_valid) begin
                // The submodule presents its intermediate value in the cycle
                // its producing state is entered, so the latency is unchanged.
                computed<=intermediate_t'(arith_resp_result);
                state<=PACK_IN;
            end
            CVT_PREP: begin
                cvt_magnitude<=cvt_prep_magnitude;
                cvt_scale<=cvt_prep_scale;
                cvt_invalid<=cvt_prep_invalid;
                cvt_sign_q<=cvt_prep_sign;
                cvt_integer_mag<=0;
                cvt_shift<=0;
                cvt_guard<=0;
                cvt_sticky<=0;
                cvt_inexact<=0;
                if (op==8'h08) begin
                    if (cvt_prep_direct)
                        computed<={1'b1,cvt_direct_value,
                                   cvt_prep_direct_flags,
                                   a.sign,256'd0,32'sd0};
                    else
                        computed<={1'b0,64'd0,5'd0,cvt_prep_sign,
                                   cvt_prep_magnitude,cvt_prep_scale};
                    state<=PACK_IN;
                end else if (op==8'h1a) begin
                    computed.direct<=0;
                    computed.value<=0;
                    computed.flags<=0;
                    computed.sign<=cvt_prep_sign;
                    computed.magnitude<=cvt_prep_magnitude;
                    computed.scale<=cvt_prep_scale;
                    state<=PACK_IN;
                end else begin
                    computed.direct<=0;
                    computed.value<=0;
                    computed.flags<=0;
                    computed.sign<=cvt_prep_sign;
                    computed.magnitude<=cvt_prep_magnitude;
                    computed.scale<=cvt_prep_scale;
                    state<=CVT_SHIFT;
                end
            end
            CVT_SHIFT: begin
                // A left shift of more than 203 bits pushes the 53-bit
                // significand past bit 255 of the working width; the truncated
                // value would hide a range violation from CVT_LIMIT, and such
                // magnitudes are always far outside the destination range, so
                // they are marked invalid here (subsuming cvt_scale >= 256).
                if (!cvt_invalid && !a.zero) begin
                    if (cvt_scale>203) begin
                        cvt_invalid<=1;
                        cvt_integer_mag<=0;
                        cvt_shift<=0;
                    end else begin
                        cvt_integer_mag<=cvt_shifted_comb;
                        cvt_shift<=cvt_shift_comb;
                    end
                end else begin
                    cvt_integer_mag<=0;
                    cvt_shift<=0;
                end
                state<=CVT_GS;
            end
            CVT_GS: begin
                cvt_guard<=cvt_guard_comb;
                cvt_sticky<=cvt_sticky_comb;
                cvt_inexact<=cvt_guard_comb | cvt_sticky_comb;
                state<=CVT_RND;
            end
            CVT_RND: begin
                cvt_increment_q<=cvt_increment_comb;
                if (cvt_increment_comb)
                    cvt_integer_mag[31:0]<=cvt_integer_mag[31:0]+1'b1;
                state<=CVT_RND_HI;
            end
            CVT_RND_HI: begin
                if (cvt_carry_lo)
                    cvt_integer_mag[255:32]<=cvt_integer_mag[255:32]+1'b1;
                state<=CVT_LIMIT;
            end
            CVT_LIMIT: begin
                computed<={1'b1,cvt_final_value,cvt_final_flags,
                           a.sign,256'd0,32'sd0};
                state<=PACK_IN;
            end
            DIV_PRESPEC0: begin
                if (immediate) begin
                    div_spec_q<=1'b1;
                    div_spec_value_q<=prepared;
                    div_spec_flags_q<=pf;
                    state<=DIV_PRESPEC1;
                end else begin
                    div_spec_q<=1'b0;
                    div_spec_value_q<=0;
                    div_spec_flags_q<=0;
                    state<=DIV_START;
                end
            end
            DIV_PRESPEC1: begin
                computed<={div_spec_q,div_spec_value_q,
                           div_spec_flags_q,1'b0,256'd0,32'sd0};
                state<=PACK_IN;
            end
            DIV_START: begin
                if (req_ready)
                    state<=ITERATE;
            end
            ITERATE: if (iter_valid) begin
                computed<={1'b0,64'd0,5'd0,iter_sign,iter_magnitude,iter_scale};
                state<=PACK_IN;
            end
            PACK_IN: begin
                pack_direct<=computed.direct;
                pack_value<=computed.value;
                pack_flags<=computed.flags;
                pack_sign<=computed.sign;
                pack_magnitude<=computed.magnitude;
                pack_scale<=computed.scale;
                state<=PACK_LOD;
            end
            PACK_LOD: begin
                pack0_msb_q<=pack_highest_set_bit(pack_magnitude);
                state<=PACK_EXP;
            end
            PACK_EXP: begin
                pack_exponent<=(pack_magnitude==0) ? pack_emin :
                                                     pack0_exponent_comb;
                state<=PACK_S0;
            end
            PACK_S0: begin
                pack0_target_scale_q<=pack0_target_scale;
                state<=PACK_SHIFT;
            end
            PACK_SHIFT: begin
                if (pack_magnitude==0) begin
                    pack_exponent<=pack_emin;
                    pack_shift_right<=1'b1;
                    pack_shift_remaining<=0;
                    pack_shift_wide<=1'b0;
                    pack_shift_exact<=1'b0;
                end else begin
                    pack_shift_right<=pack0_signed_shift>=0;
                    // Shift amounts of 256 or more cannot be produced by the
                    // binary stages (the amount has only eight bits); those
                    // cases are resolved in PACK_S2 instead, so no stage runs.
                    pack_shift_remaining<=
                    ((pack0_signed_shift<0 ?
                     -pack0_signed_shift : pack0_signed_shift)>=256 ? 32'd0 :
                    (pack0_signed_shift<0 ?
                     -pack0_signed_shift : pack0_signed_shift));
                    pack_shift_wide<=
                    ((pack0_signed_shift<0 ?
                     -pack0_signed_shift : pack0_signed_shift)>=256);
                    pack_shift_exact<=
                    ((pack0_signed_shift<0 ?
                     -pack0_signed_shift : pack0_signed_shift)==256);
                end
                pack_shifted<=pack_magnitude;
                pack_guard<=0;
                pack_sticky_q<=0;
                state<=PACK_SHIFT_1;
            end
            PACK_SHIFT_1: begin
                if (pack_shift_remaining[0]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[0];
                        pack_sticky_q<=pack_sticky_q | pack_guard;
                        pack_shifted<=pack_shifted >> 1;
                    end else begin
                        pack_shifted<=pack_shifted << 1;
                    end
                    pack_shift_remaining[0]<=1'b0;
                end
                state<=PACK_SHIFT_2;
            end
            PACK_SHIFT_2: begin
                if (pack_shift_remaining[1]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[1];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            pack_shifted[0];
                        pack_shifted<=pack_shifted >> 2;
                    end else begin
                        pack_shifted<=pack_shifted << 2;
                    end
                    pack_shift_remaining[1]<=1'b0;
                end
                state<=PACK_SHIFT_4;
            end
            PACK_SHIFT_4: begin
                if (pack_shift_remaining[2]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[3];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            (|pack_shifted[2:0]);
                        pack_shifted<=pack_shifted >> 4;
                    end else begin
                        pack_shifted<=pack_shifted << 4;
                    end
                    pack_shift_remaining[2]<=1'b0;
                end
                state<=PACK_SHIFT_8;
            end
            PACK_SHIFT_8: begin
                if (pack_shift_remaining[3]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[7];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            (|pack_shifted[6:0]);
                        pack_shifted<=pack_shifted >> 8;
                    end else begin
                        pack_shifted<=pack_shifted << 8;
                    end
                    pack_shift_remaining[3]<=1'b0;
                end
                state<=PACK_SHIFT_16;
            end
            PACK_SHIFT_16: begin
                if (pack_shift_remaining[4]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[15];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            (|pack_shifted[14:0]);
                        pack_shifted<=pack_shifted >> 16;
                    end else begin
                        pack_shifted<=pack_shifted << 16;
                    end
                    pack_shift_remaining[4]<=1'b0;
                end
                state<=PACK_SHIFT_32;
            end
            PACK_SHIFT_32: begin
                if (pack_shift_remaining[5]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[31];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            (|pack_shifted[30:0]);
                        pack_shifted<=pack_shifted >> 32;
                    end else begin
                        pack_shifted<=pack_shifted << 32;
                    end
                    pack_shift_remaining[5]<=1'b0;
                end
                state<=PACK_SHIFT_64;
            end
            PACK_SHIFT_64: begin
                if (pack_shift_remaining[6]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[63];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            (|pack_shifted[62:0]);
                        pack_shifted<=pack_shifted >> 64;
                    end else begin
                        pack_shifted<=pack_shifted << 64;
                    end
                    pack_shift_remaining[6]<=1'b0;
                end
                state<=PACK_SHIFT_128;
            end
            PACK_SHIFT_128: begin
                if (pack_shift_remaining[7]) begin
                    if (pack_shift_right) begin
                        pack_guard<=pack_shifted[127];
                        pack_sticky_q<=pack_sticky_q | pack_guard |
                            (|pack_shifted[126:0]);
                        pack_shifted<=pack_shifted >> 128;
                    end else begin
                        pack_shifted<=pack_shifted << 128;
                    end
                    pack_shift_remaining[7]<=1'b0;
                end
                state<=PACK_S2;
            end
            PACK_S2: begin
                // |target_scale - scale| >= 256 leaves nothing but the sticky
                // information, exactly as the single-cycle packer computed it.
                if (pack_shift_wide) begin
                    pack_rounded<='0;
                    if (pack_shift_right && pack_shift_exact) begin
                        pack_guard<=pack_shifted[255];
                        pack_sticky_q<=|pack_shifted[254:0];
                    end else if (pack_shift_right) begin
                        pack_guard<=1'b0;
                        pack_sticky_q<=|pack_shifted;
                    end else begin
                        pack_guard<=1'b0;
                        pack_sticky_q<=1'b0;
                    end
                end else begin
                    pack_rounded<=pack_shifted;
                end
                state<=PACK_S3;
            end
            PACK_S3: begin
                if (pack3_increment)
                    pack_rounded[31:0]<=pack_rounded[31:0]+1'b1;
                pack_inexact<=pack_guard | pack_sticky_q;
                pack_increment_q<=pack3_increment;
                state<=PACK_S3_HIGH;
            end
            PACK_S3_HIGH: begin
                if (pack_increment_q && pack_rounded[31:0]==32'd0)
                    pack_rounded[63:32]<=pack_rounded[63:32]+1'b1;
                state<=PACK_S4;
            end
            PACK_S4: begin
                pack_rounded<=pack4_rounded;
                pack_exponent<=pack4_exponent;
                state<=PACK_S5;
            end
            PACK_S5: begin
                {sn_fflags,sn_result}<=packed_result;
                state<=RESPONSE;
            end
            RESPONSE: if (sn_valid) state<=IDLE;
            default: state<=IDLE;
        endcase
    end
endmodule
