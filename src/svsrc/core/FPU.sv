// Single in-flight RV64FD unit. Stage boundaries follow FPU.hpp.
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

typedef struct packed { logic direct; logic [63:0] value; logic [4:0] flags; logic sign; logic [255:0] magnitude; logic signed [31:0] scale; } intermediate_t;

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

    typedef enum logic [2:0] {IDLE,COMPUTE,PACK,RESPONSE,ITERATE} state_t;
    state_t state;
    operand_t a,b,c;
    intermediate_t computed,next_computed;
    logic [31:0] inst;
    logic [63:0] x;
    logic d,input_d,input_fused;
    logic [2:0] rm;
    logic [7:0] input_rm,op,f7,f3;
    logic fused,divop,sqrtop,immediate,req_ready,iter_valid,iter_sign;
    logic [63:0] prepared;
    logic [4:0] pf;
    logic signed [31:0] prepare_scale,iter_scale;
    logic [255:0] iter_magnitude;
    logic prepare_sign;
    logic [68:0] packed_result;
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
        .req_valid(state==COMPUTE && (divop||sqrtop) && !immediate),.req_ready,
        .req_sqrt(sqrtop),.req_sign(prepare_sign),.req_significand_a({11'd0,a.sig}),
        .req_significand_b({11'd0,b.sig}),.req_scale(prepare_scale),
        .resp_valid(iter_valid),.resp_ready(state==ITERATE),.resp_sign(iter_sign),
        .resp_magnitude(iter_magnitude),.resp_scale(iter_scale),.busy());

    // Stage 2 produces unrounded data. Only PACK invokes the shared packer.
    always_comb begin
        next_computed=misc_calc(a,b,op,f3,x,d);
        if (fused) next_computed=fma_calc(a,b,c,d,
            inst[6:0]==7'h4b || inst[6:0]==7'h4f,
            inst[6:0]==7'h47 || inst[6:0]==7'h4f,rm);
        else if (op==0 || op==1) next_computed=add_calc(a,b,d,op==1,rm);
        else if (op==2) next_computed=mul_calc(a,b,d);
        else if (op==8 || op==24 || op==26)
            next_computed=convert_calc(a,op,f7,{3'd0,inst[24:20]},x,d,rm);
        if (divop || sqrtop) next_computed={1'b1,prepared,pf,1'b0,256'd0,32'sd0};
    end
    assign packed_result=computed.direct ? {computed.flags,computed.value} :
        pack_calc(computed.sign,computed.magnitude,computed.scale,d,rm);
    always_ff @(posedge clk) begin
        if (!rstn) begin
            state<=IDLE; inst<=0; x<=0; d<=0; rm<=0;
            a<=decode_operand(0,1); b<=decode_operand(0,1); c<=decode_operand(0,1);
            computed<='0; sn_result<=0; sn_fflags<=0;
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
            COMPUTE: if ((divop||sqrtop) && !immediate) begin
                if (req_ready) state<=ITERATE;
            end else begin computed<=next_computed; state<=PACK; end
            ITERATE: if (iter_valid) begin
                computed<={1'b0,64'd0,5'd0,iter_sign,iter_magnitude,iter_scale};
                state<=PACK;
            end
            PACK: begin
                {sn_fflags,sn_result}<=packed_result;
                state<=RESPONSE;
            end
            RESPONSE: if (sn_valid) state<=IDLE;
            default: state<=IDLE;
        endcase
    end
endmodule
