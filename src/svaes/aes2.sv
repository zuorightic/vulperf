// ---------------------------------------------------------------------------
// aes2 - AES-128 encryption unit (two-stage, one AES round per two cycles).
//
// Protocol:
//   * The round datapath is split into S1 (SubBytes/ShiftRows/key expansion)
//     and S2 (MixColumns/AddRoundKey).  The two stages hold independent round
//     counters, so two blocks can be in flight at once.  A block is produced
//     exactly 20 cycles after acceptance.
//   * One (OutData, OutKey) pair is produced per encryption through a
//     valid-only port group: out_valid pulses for one cycle exactly 20 cycles
//     after acceptance; OutData is the ciphertext and OutKey echoes the key.
//
// PPA-oriented implementation notes:
//   * The two half-round datapaths are registered separately, halving the
//     former round critical path without unrolling the ten AES rounds.
//   * ShiftRows is a pure wire permutation (explicit byte-slice concatenation,
//     no barrel shifter / loop index arithmetic -> zero logic, best QoR).
//   * MixColumns uses the XOR-tree form with one shared xtime (GF(2^8)
//     doubling) per coefficient: 4 shift/xor multipliers per column instead of
//     16 full constant multipliers.
//   * Round keys are expanded on the fly (4 S-boxes + 2-input XOR chain) - no
//     176 B key-schedule memory and no wide output muxes.
//   * S-box is a flat 256-entry case function, mapped by synthesis to LUT ROM;
//     all 16 state lookups + 4 key-schedule lookups run in parallel in S1.
//   * All outputs are registered and reset is synchronous active-low, which
//     avoids asynchronous reset removal/recovery timing and eases scan/CDC.
//   * The original key travels with each pipeline entry, so an overlapped
//     accept cannot corrupt the finishing block's out_key.
// ---------------------------------------------------------------------------

`default_nettype none

module aes2 (
    input  wire         clk,
    input  wire         rstn,
    // Input: one (Data, Key) pair per encryption, valid-ready
    input  wire         in_valid,
    output wire         in_ready,
    input  wire [127:0] in_data,
    input  wire [127:0] in_key,
    // Output: one (OutData, OutKey) pair per encryption, valid-only
    output logic        out_valid,
    output logic [127:0] out_data,
    output logic [127:0] out_key
);

    // S1 contains the input to a round; S2 contains the output of S1 for the
    // same round.  A zero round value means that the corresponding stage is
    // empty.  Keeping counters per stage is essential: the two blocks swap
    // stages every cycle while progressing through different round numbers.
    logic [3:0]   s1_round, s2_round;
    logic [127:0] s1_state_r, s1_key_r, s1_key_orig_r;
    logic [127:0] s2_state_r, s2_key_r, s2_key_orig_r;
    logic [127:0] out_data_r;
    logic [127:0] out_key_r;

    // S2 normally feeds its completed non-final round back into S1.  In that
    // case it owns the S1 register and input must wait.  An empty or final S2
    // leaves S1 available for a new block, including while the other block
    // finishes.
    assign in_ready = (s2_round == 4'd0) | (s2_round == 4'd10);

    // --------------------------- GF(2^8) S-box ----------------------------
    function automatic logic [7:0] sbox8(input logic [7:0] a);
        case (a)
            8'h00: sbox8 = 8'h63; 8'h01: sbox8 = 8'h7c; 8'h02: sbox8 = 8'h77; 8'h03: sbox8 = 8'h7b;
            8'h04: sbox8 = 8'hf2; 8'h05: sbox8 = 8'h6b; 8'h06: sbox8 = 8'h6f; 8'h07: sbox8 = 8'hc5;
            8'h08: sbox8 = 8'h30; 8'h09: sbox8 = 8'h01; 8'h0a: sbox8 = 8'h67; 8'h0b: sbox8 = 8'h2b;
            8'h0c: sbox8 = 8'hfe; 8'h0d: sbox8 = 8'hd7; 8'h0e: sbox8 = 8'hab; 8'h0f: sbox8 = 8'h76;
            8'h10: sbox8 = 8'hca; 8'h11: sbox8 = 8'h82; 8'h12: sbox8 = 8'hc9; 8'h13: sbox8 = 8'h7d;
            8'h14: sbox8 = 8'hfa; 8'h15: sbox8 = 8'h59; 8'h16: sbox8 = 8'h47; 8'h17: sbox8 = 8'hf0;
            8'h18: sbox8 = 8'had; 8'h19: sbox8 = 8'hd4; 8'h1a: sbox8 = 8'ha2; 8'h1b: sbox8 = 8'haf;
            8'h1c: sbox8 = 8'h9c; 8'h1d: sbox8 = 8'ha4; 8'h1e: sbox8 = 8'h72; 8'h1f: sbox8 = 8'hc0;
            8'h20: sbox8 = 8'hb7; 8'h21: sbox8 = 8'hfd; 8'h22: sbox8 = 8'h93; 8'h23: sbox8 = 8'h26;
            8'h24: sbox8 = 8'h36; 8'h25: sbox8 = 8'h3f; 8'h26: sbox8 = 8'hf7; 8'h27: sbox8 = 8'hcc;
            8'h28: sbox8 = 8'h34; 8'h29: sbox8 = 8'ha5; 8'h2a: sbox8 = 8'he5; 8'h2b: sbox8 = 8'hf1;
            8'h2c: sbox8 = 8'h71; 8'h2d: sbox8 = 8'hd8; 8'h2e: sbox8 = 8'h31; 8'h2f: sbox8 = 8'h15;
            8'h30: sbox8 = 8'h04; 8'h31: sbox8 = 8'hc7; 8'h32: sbox8 = 8'h23; 8'h33: sbox8 = 8'hc3;
            8'h34: sbox8 = 8'h18; 8'h35: sbox8 = 8'h96; 8'h36: sbox8 = 8'h05; 8'h37: sbox8 = 8'h9a;
            8'h38: sbox8 = 8'h07; 8'h39: sbox8 = 8'h12; 8'h3a: sbox8 = 8'h80; 8'h3b: sbox8 = 8'he2;
            8'h3c: sbox8 = 8'heb; 8'h3d: sbox8 = 8'h27; 8'h3e: sbox8 = 8'hb2; 8'h3f: sbox8 = 8'h75;
            8'h40: sbox8 = 8'h09; 8'h41: sbox8 = 8'h83; 8'h42: sbox8 = 8'h2c; 8'h43: sbox8 = 8'h1a;
            8'h44: sbox8 = 8'h1b; 8'h45: sbox8 = 8'h6e; 8'h46: sbox8 = 8'h5a; 8'h47: sbox8 = 8'ha0;
            8'h48: sbox8 = 8'h52; 8'h49: sbox8 = 8'h3b; 8'h4a: sbox8 = 8'hd6; 8'h4b: sbox8 = 8'hb3;
            8'h4c: sbox8 = 8'h29; 8'h4d: sbox8 = 8'he3; 8'h4e: sbox8 = 8'h2f; 8'h4f: sbox8 = 8'h84;
            8'h50: sbox8 = 8'h53; 8'h51: sbox8 = 8'hd1; 8'h52: sbox8 = 8'h00; 8'h53: sbox8 = 8'hed;
            8'h54: sbox8 = 8'h20; 8'h55: sbox8 = 8'hfc; 8'h56: sbox8 = 8'hb1; 8'h57: sbox8 = 8'h5b;
            8'h58: sbox8 = 8'h6a; 8'h59: sbox8 = 8'hcb; 8'h5a: sbox8 = 8'hbe; 8'h5b: sbox8 = 8'h39;
            8'h5c: sbox8 = 8'h4a; 8'h5d: sbox8 = 8'h4c; 8'h5e: sbox8 = 8'h58; 8'h5f: sbox8 = 8'hcf;
            8'h60: sbox8 = 8'hd0; 8'h61: sbox8 = 8'hef; 8'h62: sbox8 = 8'haa; 8'h63: sbox8 = 8'hfb;
            8'h64: sbox8 = 8'h43; 8'h65: sbox8 = 8'h4d; 8'h66: sbox8 = 8'h33; 8'h67: sbox8 = 8'h85;
            8'h68: sbox8 = 8'h45; 8'h69: sbox8 = 8'hf9; 8'h6a: sbox8 = 8'h02; 8'h6b: sbox8 = 8'h7f;
            8'h6c: sbox8 = 8'h50; 8'h6d: sbox8 = 8'h3c; 8'h6e: sbox8 = 8'h9f; 8'h6f: sbox8 = 8'ha8;
            8'h70: sbox8 = 8'h51; 8'h71: sbox8 = 8'ha3; 8'h72: sbox8 = 8'h40; 8'h73: sbox8 = 8'h8f;
            8'h74: sbox8 = 8'h92; 8'h75: sbox8 = 8'h9d; 8'h76: sbox8 = 8'h38; 8'h77: sbox8 = 8'hf5;
            8'h78: sbox8 = 8'hbc; 8'h79: sbox8 = 8'hb6; 8'h7a: sbox8 = 8'hda; 8'h7b: sbox8 = 8'h21;
            8'h7c: sbox8 = 8'h10; 8'h7d: sbox8 = 8'hff; 8'h7e: sbox8 = 8'hf3; 8'h7f: sbox8 = 8'hd2;
            8'h80: sbox8 = 8'hcd; 8'h81: sbox8 = 8'h0c; 8'h82: sbox8 = 8'h13; 8'h83: sbox8 = 8'hec;
            8'h84: sbox8 = 8'h5f; 8'h85: sbox8 = 8'h97; 8'h86: sbox8 = 8'h44; 8'h87: sbox8 = 8'h17;
            8'h88: sbox8 = 8'hc4; 8'h89: sbox8 = 8'ha7; 8'h8a: sbox8 = 8'h7e; 8'h8b: sbox8 = 8'h3d;
            8'h8c: sbox8 = 8'h64; 8'h8d: sbox8 = 8'h5d; 8'h8e: sbox8 = 8'h19; 8'h8f: sbox8 = 8'h73;
            8'h90: sbox8 = 8'h60; 8'h91: sbox8 = 8'h81; 8'h92: sbox8 = 8'h4f; 8'h93: sbox8 = 8'hdc;
            8'h94: sbox8 = 8'h22; 8'h95: sbox8 = 8'h2a; 8'h96: sbox8 = 8'h90; 8'h97: sbox8 = 8'h88;
            8'h98: sbox8 = 8'h46; 8'h99: sbox8 = 8'hee; 8'h9a: sbox8 = 8'hb8; 8'h9b: sbox8 = 8'h14;
            8'h9c: sbox8 = 8'hde; 8'h9d: sbox8 = 8'h5e; 8'h9e: sbox8 = 8'h0b; 8'h9f: sbox8 = 8'hdb;
            8'ha0: sbox8 = 8'he0; 8'ha1: sbox8 = 8'h32; 8'ha2: sbox8 = 8'h3a; 8'ha3: sbox8 = 8'h0a;
            8'ha4: sbox8 = 8'h49; 8'ha5: sbox8 = 8'h06; 8'ha6: sbox8 = 8'h24; 8'ha7: sbox8 = 8'h5c;
            8'ha8: sbox8 = 8'hc2; 8'ha9: sbox8 = 8'hd3; 8'haa: sbox8 = 8'hac; 8'hab: sbox8 = 8'h62;
            8'hac: sbox8 = 8'h91; 8'had: sbox8 = 8'h95; 8'hae: sbox8 = 8'he4; 8'haf: sbox8 = 8'h79;
            8'hb0: sbox8 = 8'he7; 8'hb1: sbox8 = 8'hc8; 8'hb2: sbox8 = 8'h37; 8'hb3: sbox8 = 8'h6d;
            8'hb4: sbox8 = 8'h8d; 8'hb5: sbox8 = 8'hd5; 8'hb6: sbox8 = 8'h4e; 8'hb7: sbox8 = 8'ha9;
            8'hb8: sbox8 = 8'h6c; 8'hb9: sbox8 = 8'h56; 8'hba: sbox8 = 8'hf4; 8'hbb: sbox8 = 8'hea;
            8'hbc: sbox8 = 8'h65; 8'hbd: sbox8 = 8'h7a; 8'hbe: sbox8 = 8'hae; 8'hbf: sbox8 = 8'h08;
            8'hc0: sbox8 = 8'hba; 8'hc1: sbox8 = 8'h78; 8'hc2: sbox8 = 8'h25; 8'hc3: sbox8 = 8'h2e;
            8'hc4: sbox8 = 8'h1c; 8'hc5: sbox8 = 8'ha6; 8'hc6: sbox8 = 8'hb4; 8'hc7: sbox8 = 8'hc6;
            8'hc8: sbox8 = 8'he8; 8'hc9: sbox8 = 8'hdd; 8'hca: sbox8 = 8'h74; 8'hcb: sbox8 = 8'h1f;
            8'hcc: sbox8 = 8'h4b; 8'hcd: sbox8 = 8'hbd; 8'hce: sbox8 = 8'h8b; 8'hcf: sbox8 = 8'h8a;
            8'hd0: sbox8 = 8'h70; 8'hd1: sbox8 = 8'h3e; 8'hd2: sbox8 = 8'hb5; 8'hd3: sbox8 = 8'h66;
            8'hd4: sbox8 = 8'h48; 8'hd5: sbox8 = 8'h03; 8'hd6: sbox8 = 8'hf6; 8'hd7: sbox8 = 8'h0e;
            8'hd8: sbox8 = 8'h61; 8'hd9: sbox8 = 8'h35; 8'hda: sbox8 = 8'h57; 8'hdb: sbox8 = 8'hb9;
            8'hdc: sbox8 = 8'h86; 8'hdd: sbox8 = 8'hc1; 8'hde: sbox8 = 8'h1d; 8'hdf: sbox8 = 8'h9e;
            8'he0: sbox8 = 8'he1; 8'he1: sbox8 = 8'hf8; 8'he2: sbox8 = 8'h98; 8'he3: sbox8 = 8'h11;
            8'he4: sbox8 = 8'h69; 8'he5: sbox8 = 8'hd9; 8'he6: sbox8 = 8'h8e; 8'he7: sbox8 = 8'h94;
            8'he8: sbox8 = 8'h9b; 8'he9: sbox8 = 8'h1e; 8'hea: sbox8 = 8'h87; 8'heb: sbox8 = 8'he9;
            8'hec: sbox8 = 8'hce; 8'hed: sbox8 = 8'h55; 8'hee: sbox8 = 8'h28; 8'hef: sbox8 = 8'hdf;
            8'hf0: sbox8 = 8'h8c; 8'hf1: sbox8 = 8'ha1; 8'hf2: sbox8 = 8'h89; 8'hf3: sbox8 = 8'h0d;
            8'hf4: sbox8 = 8'hbf; 8'hf5: sbox8 = 8'he6; 8'hf6: sbox8 = 8'h42; 8'hf7: sbox8 = 8'h68;
            8'hf8: sbox8 = 8'h41; 8'hf9: sbox8 = 8'h99; 8'hfa: sbox8 = 8'h2d; 8'hfb: sbox8 = 8'h0f;
            8'hfc: sbox8 = 8'hb0; 8'hfd: sbox8 = 8'h54; 8'hfe: sbox8 = 8'hbb; 8'hff: sbox8 = 8'h16;
            default: sbox8 = 8'h00;
        endcase
    endfunction

    // ------------------------ GF(2^8) helpers -----------------------------
    // xtime: multiply by 2 in GF(2^8); shared by all MixColumns coefficients.
    function automatic logic [7:0] xtime(input logic [7:0] a);
        return {a[6:0], 1'b0} ^ ({8{a[7]}} & 8'h1b);
    endfunction

    // One MixColumns column: XOR-tree form, 4 shared xtime calls per column
    // (b0,b1,b2,b3 are the column bytes).
    function automatic logic [31:0] mix_col(input logic [31:0] col);
        logic [7:0] b0, b1, b2, b3, t;
        b0 = col[31:24]; b1 = col[23:16]; b2 = col[15:8]; b3 = col[7:0];
        t  = b0 ^ b1 ^ b2 ^ b3;
        return {b0 ^ t ^ xtime(b0 ^ b1),
                b1 ^ t ^ xtime(b1 ^ b2),
                b2 ^ t ^ xtime(b2 ^ b3),
                b3 ^ t ^ xtime(b3 ^ b0)};
    endfunction

    function automatic logic [127:0] mix_columns(input logic [127:0] s);
        return {mix_col(s[127:96]), mix_col(s[95:64]),
                mix_col(s[63:32]),  mix_col(s[31:0])};
    endfunction

    // --------------------------- ShiftRows --------------------------------
    // Pure wire permutation (state bytes are column-major, MSB-first).
    function automatic logic [127:0] shift_rows(input logic [127:0] s);
        return {s[127:120], s[087:080], s[047:040], s[007:000],
                s[095:088], s[055:048], s[015:008], s[103:096],
                s[063:056], s[023:016], s[111:104], s[071:064],
                s[031:024], s[119:112], s[079:072], s[039:032]};
    endfunction

    function automatic logic [127:0] sub_bytes(input logic [127:0] s);
        return {sbox8(s[127:120]), sbox8(s[119:112]), sbox8(s[111:104]), sbox8(s[103:096]),
                sbox8(s[095:088]), sbox8(s[087:080]), sbox8(s[079:072]), sbox8(s[071:064]),
                sbox8(s[063:056]), sbox8(s[055:048]), sbox8(s[047:040]), sbox8(s[039:032]),
                sbox8(s[031:024]), sbox8(s[023:016]), sbox8(s[015:008]), sbox8(s[007:000])};
    endfunction

    // ------------------- on-the-fly round-key schedule --------------------
    function automatic logic [7:0] rcon_val(input logic [3:0] r);
        case (r)
            4'd1:  rcon_val = 8'h01; 4'd2:  rcon_val = 8'h02;
            4'd3:  rcon_val = 8'h04; 4'd4:  rcon_val = 8'h08;
            4'd5:  rcon_val = 8'h10; 4'd6:  rcon_val = 8'h20;
            4'd7:  rcon_val = 8'h40; 4'd8:  rcon_val = 8'h80;
            4'd9:  rcon_val = 8'h1b; 4'd10: rcon_val = 8'h36;
            default: rcon_val = 8'h00;
        endcase
    endfunction

    // K(i) = f(K(i-1)): SubWord(RotWord(last word)) xor Rcon feeds a 2-input
    // XOR chain across the remaining words - no key memory, no wide muxes.
    function automatic logic [127:0] key_expand(input logic [127:0] k,
                                                input logic [7:0]   rc);
        logic [31:0] w3, w2, w1, w0, gw;
        gw = {sbox8(k[23:16]) ^ rc,        // SubWord(RotWord) xor Rcon
              sbox8(k[15:08]),
              sbox8(k[07:00]),
              sbox8(k[31:24])};
        w3 = k[127:96] ^ gw;
        w2 = k[ 95:64] ^ w3;
        w1 = k[ 63:32] ^ w2;
        w0 = k[ 31: 0] ^ w1;
        return {w3, w2, w1, w0};
    endfunction

    // ------------------------- round datapath -----------------------------
    logic [127:0] s1_key_next, s1_sr, s2_mc;
    logic [7:0]   s1_rc;

    // S1: nonlinear/permutation half of an AES round plus the on-the-fly
    // key schedule.  S2 contains only the linear half and AddRoundKey.
    assign s1_rc       = rcon_val(s1_round);
    assign s1_key_next = key_expand(s1_key_r, s1_rc);
    assign s1_sr       = shift_rows(sub_bytes(s1_state_r));
    assign s2_mc       = mix_columns(s2_state_r);

    always_ff @(posedge clk) begin
        if (!rstn) begin
            s1_round      <= 4'd0;
            s2_round      <= 4'd0;
            s1_state_r    <= 128'd0;
            s1_key_r      <= 128'd0;
            s1_key_orig_r <= 128'd0;
            s2_state_r    <= 128'd0;
            s2_key_r      <= 128'd0;
            s2_key_orig_r <= 128'd0;
            out_valid     <= 1'b0;
            out_data_r    <= 128'd0;
            out_key_r     <= 128'd0;
        end else begin
            out_valid <= 1'b0;

            // S2 completes the linear half of its round.  Rounds 1..9 feed
            // the next-round state back to S1; round 10 bypasses MixColumns
            // and commits the ciphertext.
            if (s2_round == 4'd10) begin
                out_data_r <= s2_state_r ^ s2_key_r;
                out_key_r  <= s2_key_orig_r;
                out_valid  <= 1'b1;
            end

            // S1's result always advances into S2.  This assignment and the
            // S1 feedback below are deliberately independent: two different
            // blocks can make progress on the same edge.
            if (s1_round != 4'd0) begin
                s2_state_r    <= s1_sr;
                s2_key_r      <= s1_key_next;
                s2_key_orig_r <= s1_key_orig_r;
                s2_round      <= s1_round;
            end else begin
                s2_round <= 4'd0;
            end

            // A non-final S2 result has priority because it must return to
            // S1 for its following round.  Otherwise S1 can accept a block.
            if ((s2_round != 4'd0) && (s2_round != 4'd10)) begin
                s1_state_r    <= s2_mc ^ s2_key_r;
                s1_key_r      <= s2_key_r;
                s1_key_orig_r <= s2_key_orig_r;
                s1_round      <= s2_round + 4'd1;
            end else if (in_valid) begin
                // Fold initial AddRoundKey(K0) into the S1 state load.
                s1_state_r    <= in_data ^ in_key;
                s1_key_r      <= in_key;
                s1_key_orig_r <= in_key;
                s1_round      <= 4'd1;
            end else begin
                s1_round <= 4'd0;
            end
        end
    end

    assign out_data = out_data_r;
    assign out_key  = out_key_r;

endmodule

`default_nettype wire
