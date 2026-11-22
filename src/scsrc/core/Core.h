// Synthesizable SystemC mirror of svsrc/core/Core.sv.
//
// RV64IMFD five-stage pipeline with the same module split as the SV reference
// (Core, BranchPredictor, MDU, FPU, FPDivSqrt). `comb()` is the `always_comb`
// block, `seq()` is the `always_ff` block; they are run by one process per
// clock/input event so every signal still has a single driver.
//
// Instruction memory is combinational; data memory uses a same-cycle
// valid/ready transaction with aligned 64-bit data and byte write enables.
// IF/ID, ID/EX, EX/MEM and MEM/WB are real register stages; the multi-cycle
// MDU/FPU units are started and drained across as many clock edges as the RTL
// takes, never shortcut in a single combinational evaluation.
#ifndef SCSRC_CORE_CORE_H
#define SCSRC_CORE_CORE_H

#include <systemc>

#include "BranchPredictor.h"
#include "FPU.h"
#include "MDU.h"

SC_MODULE(Core) {
    using u3 = sc_dt::sc_uint<3>;
    using u4 = sc_dt::sc_uint<4>;
    using u5 = sc_dt::sc_uint<5>;
    using u6 = sc_dt::sc_uint<6>;
    using u7 = sc_dt::sc_uint<7>;
    using u8 = sc_dt::sc_uint<8>;
    using u32 = sc_dt::sc_uint<32>;
    using u64 = sc_dt::sc_uint<64>;

    struct decoded_t {
        bool legal{false}, writes_rd{false}, writes_frd{false}, use_rs1{false}, use_rs2{false};
        bool use_frs1{false}, use_frs2{false}, use_frs3{false}, use_imm{false}, word_op{false};
        bool is_lui{false}, is_auipc{false}, is_jal{false}, is_jalr{false}, is_branch{false};
        bool is_load{false}, is_store{false};
        bool is_fence{false}, is_muldiv{false}, is_fpu{false}, is_float_mem{false}, is_fp_csr{false};
        u5 rd{0}, rs1{0}, rs2{0}, frs3{0};
        u4 alu_op{0}, muldiv_op{0}, mem_width{0};
        u3 branch_op{0};
        bool mem_unsigned{false};
        u32 inst{0};
        u64 imm{0};
    };

    struct ifid_t {
        bool valid{false}, prediction_hit{false};
        u64 pc{0}, predicted_next_pc{0};
        u32 inst{0};
    };

    struct idex_t {
        bool valid{false}, prediction_hit{false};
        u64 pc{0}, predicted_next_pc{0}, rs1_value{0}, rs2_value{0};
        u64 frs1_value{0}, frs2_value{0}, frs3_value{0};
        decoded_t dec{};
    };

    // WB uses the same payload layout; memory fields are ignored there.
    struct result_t {
        bool valid{false}, writes_rd{false}, writes_frd{false};
        bool is_load{false}, is_store{false}, is_float_mem{false};
        bool mem_unsigned{false}, writes_fflags{false}, writes_frm{false}, error{false};
        u64 pc{0}, result{0}, mem_addr{0}, store_data{0}, error_value{0};
        u32 inst{0};
        u5 rd{0}, fflags{0}, new_fflags{0};
        u3 new_frm{0}, error_code{0};
        u4 mem_width{0};
    };

    // ------------------------------------------------- gates and parameters
    static constexpr unsigned ADD = 0, SUB = 1, SLL = 2, SLT = 3, SLTU = 4;
    static constexpr unsigned XOR_ = 5, SRL = 6, SRA = 7, OR_ = 8, AND_ = 9;

    u64 cfg_reset_pc{0};
    // Register-file observation ports are pure debug outputs: the architectural
    // state lives in st_registers/st_float_registers and is unaffected by this
    // switch. Long benchmarks can disable the per-cycle dump of 64 ports.
    bool cfg_export_regfile{true};

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_out<bool> ifetch_valid{"ifetch_valid"};
    sc_core::sc_out<u64> ifetch_addr{"ifetch_addr"};
    sc_core::sc_in<u32> ifetch_inst{"ifetch_inst"};
    sc_core::sc_out<bool> dmem_valid{"dmem_valid"};
    sc_core::sc_out<bool> dmem_write{"dmem_write"};
    sc_core::sc_out<u64> dmem_addr{"dmem_addr"};
    sc_core::sc_out<u64> dmem_wdata{"dmem_wdata"};
    sc_core::sc_out<u8> dmem_wmask{"dmem_wmask"};
    sc_core::sc_in<bool> dmem_ready{"dmem_ready"};
    sc_core::sc_in<u64> dmem_rdata{"dmem_rdata"};
    sc_core::sc_out<u64> cycle_count{"cycle_count"};
    sc_core::sc_out<u64> instret_count{"instret_count"};
    sc_core::sc_out<u64> next_fetch_pc{"next_fetch_pc"};
    sc_core::sc_vector<sc_core::sc_out<u64>> registers{"registers", 32};
    sc_core::sc_vector<sc_core::sc_out<u64>> float_registers{"float_registers", 32};
    sc_core::sc_out<u5> fflags{"fflags"};
    sc_core::sc_out<u3> frm{"frm"};
    sc_core::sc_out<u4> pipeline_valid{"pipeline_valid"};
    sc_core::sc_out<bool> muldiv_busy{"muldiv_busy"};
    sc_core::sc_out<bool> fpu_busy{"fpu_busy"};
    sc_core::sc_out<u6> muldiv_remaining{"muldiv_remaining"};
    sc_core::sc_out<bool> error_pending{"error_pending"};
    sc_core::sc_out<u3> error_code{"error_code"};
    sc_core::sc_out<u64> error_pc{"error_pc"};
    sc_core::sc_out<u64> error_value{"error_value"};
    sc_core::sc_out<u32> error_inst{"error_inst"};
    sc_core::sc_out<u64> prediction_count{"prediction_count"};
    sc_core::sc_out<u64> misprediction_count{"misprediction_count"};
    sc_core::sc_out<u64> btb_hit_count{"btb_hit_count"};

    BranchPredictor branch_predictor{"branch_predictor"};
    MDU mdu{"mdu"};
    FPU fpu{"fpu"};

    SC_HAS_PROCESS(Core);
    Core(sc_core::sc_module_name nm, sc_dt::sc_uint<64> reset_pc = 0,
         bool export_regfile = true)
        : sc_module(nm), cfg_reset_pc(reset_pc), cfg_export_regfile(export_regfile) {
        branch_predictor.clk(clk);
        branch_predictor.rstn(rstn);
        branch_predictor.predict_pc(bp_predict_pc);
        branch_predictor.predicted_next_pc(bp_predicted_next_pc);
        branch_predictor.predicted_hit(bp_predicted_hit);
        branch_predictor.predicted_taken(bp_predicted_taken);
        branch_predictor.update_valid(bp_update_valid);
        branch_predictor.update_pc(bp_update_pc);
        branch_predictor.update_target(bp_update_target);
        branch_predictor.update_actual_next_pc(bp_update_actual_next_pc);
        branch_predictor.update_predicted_next_pc(bp_update_predicted_next_pc);
        branch_predictor.update_predicted_hit(bp_update_predicted_hit);
        branch_predictor.update_conditional(bp_update_conditional);
        branch_predictor.update_taken(bp_update_taken);
        branch_predictor.prediction_count(prediction_count);
        branch_predictor.misprediction_count(misprediction_count);
        branch_predictor.btb_hit_count(btb_hit_count);

        mdu.clk(clk);
        mdu.rstn(rstn);
        mdu.s1_valid(mdu_in);
        mdu.s1_ready(mdu_in_ready);
        mdu.s1_op(mdu_op);
        mdu.s1_word(mdu_word);
        mdu.s1_lhs(mdu_lhs);
        mdu.s1_rhs(mdu_rhs);
        mdu.sn_valid(mdu_out);
        mdu.sn_ready(mdu_out_ready);
        mdu.sn_result(mdu_result);
        mdu.busy(muldiv_busy);
        mdu.remaining(muldiv_remaining);

        fpu.clk(clk);
        fpu.rstn(rstn);
        fpu.s1_valid(fpu_in);
        fpu.s1_ready(fpu_in_ready);
        fpu.s1_inst(fpu_inst);
        fpu.s1_rs1(fpu_rs1);
        fpu.s1_rs2(fpu_rs2);
        fpu.s1_rs3(fpu_rs3);
        fpu.s1_frm(fpu_frm);
        fpu.sn_valid(fpu_out);
        fpu.sn_ready(fpu_out_ready);
        fpu.sn_result(fpu_result);
        fpu.sn_fflags(fpu_flags);
        fpu.busy(fpu_busy);

        SC_METHOD(eval);
        sensitive << clk.pos() << ifetch_inst << dmem_ready << dmem_rdata << bp_predicted_next_pc
                  << bp_predicted_hit << bp_predicted_taken << mdu_in_ready << mdu_out_ready
                  << mdu_result << fpu_in_ready << fpu_out_ready << fpu_result << fpu_flags;
    }

    void eval() {
        if (clk.posedge()) seq();
        comb();
    }

    // ------------------------------------------------------------- helpers
    template <class T>
    static bool bit(const T& b) {
        return b.to_bool();
    }

    static u64 sext32(const sc_dt::sc_uint<32>& x) {
        u64 r = u64(x);
        if (bit(x[31])) r = u64(r | u64(0xffffffff00000000ull));
        return r;
    }

    static decoded_t decode(const u32& ins) {
        decoded_t d{};
        d.legal = true;
        d.inst = ins;
        d.mem_width = u4(8);
        d.rd = u5(ins.range(11, 7));
        d.rs1 = u5(ins.range(19, 15));
        d.rs2 = u5(ins.range(24, 20));
        d.frs3 = u5(ins.range(31, 27));
        const u7 op = u7(ins.range(6, 0));
        const u3 f3 = u3(ins.range(14, 12));
        const u7 f7 = u7(ins.range(31, 25));
        const u5 fp_op = u5(ins.range(31, 27));
        const bool valid_rm = (f3 <= 4) || (f3 == 7);
        d.imm = u64(ins.range(31, 20)) | (bit(ins[31]) ? u64(0xfffffffffffff000ull) : u64(0));

        if (op == 0x37 || op == 0x17) {
            d.is_lui = (op == 0x37);
            d.is_auipc = (op == 0x17);
            d.writes_rd = true;
            d.imm = sext32(u32(u32(ins.range(31, 12)) << 12));
        } else if (op == 0x6f) {
            d.is_jal = true;
            d.writes_rd = true;
            // {{43{ins[31]}},ins[31],ins[19:12],ins[20],ins[30:21],1'b0}:
            // the immediate is 21 bits wide, so the sign fill starts at bit 20
            // (bit 20 itself is ins[31]).
            u64 imm = u64(ins.range(19, 12)) << 12;
            imm = u64(imm | (u64(bit(ins[20]) ? 1 : 0) << 11));
            imm = u64(imm | (u64(ins.range(30, 21)) << 1));
            if (bit(ins[31])) imm = u64(imm | u64(0xfffffffffff00000ull));
            d.imm = imm;
        } else if (op == 0x67) {
            d.is_jalr = true;
            d.writes_rd = true;
            d.use_rs1 = true;
            d.legal = (f3 == 0);
        } else if (op == 0x63) {
            d.is_branch = true;
            d.use_rs1 = true;
            d.use_rs2 = true;
            d.branch_op = f3;
            u64 imm = u64(ins.range(7, 7)) << 11;
            imm = u64(imm | (u64(ins.range(30, 25)) << 5));
            imm = u64(imm | (u64(ins.range(11, 8)) << 1));
            if (bit(ins[31])) imm = u64(imm | u64(0xfffffffffffff000ull));
            d.imm = imm;
            d.legal = (f3 == 0 || f3 == 1 || f3 >= 4);
        } else if (op == 0x03 || op == 0x07 || op == 0x23 || op == 0x27) {
            d.is_store = (op == 0x23) || (op == 0x27);
            d.is_load = !d.is_store;
            d.is_float_mem = (op == 0x07) || (op == 0x27);
            d.use_rs1 = true;
            d.use_rs2 = d.is_store && !d.is_float_mem;
            d.use_frs2 = d.is_store && d.is_float_mem;
            d.writes_rd = d.is_load && !d.is_float_mem;
            d.writes_frd = d.is_load && d.is_float_mem;
            if (d.is_store) {
                u64 imm = u64((u64(ins.range(31, 25)) << 5) | u64(ins.range(11, 7)));
                if (bit(ins[31])) imm = u64(imm | u64(0xfffffffffffff000ull));
                d.imm = imm;
            }
            d.mem_width = u4(u4(1) << f3.range(1, 0).to_uint());
            d.mem_unsigned = bit(f3[2]);
            if (d.is_float_mem) d.legal = (f3 == 2 || f3 == 3);
            else d.legal = d.is_store ? (f3 <= 3) : (f3 <= 6);
        } else if (op == 0x43 || op == 0x47 || op == 0x4b || op == 0x4f) {
            d.is_fpu = true;
            d.writes_frd = true;
            d.use_frs1 = true;
            d.use_frs2 = true;
            d.use_frs3 = true;
            d.legal = (ins.range(26, 25) <= 1) && valid_rm;
        } else if (op == 0x53) {
            d.is_fpu = true;
            d.legal = (ins.range(26, 25) <= 1);
            if (fp_op <= 3) {
                d.writes_frd = true;
                d.use_frs1 = true;
                d.use_frs2 = true;
                d.legal = d.legal && valid_rm;
            } else if (fp_op == 11) {
                d.writes_frd = true;
                d.use_frs1 = true;
                d.legal = d.legal && (d.rs2 == 0) && valid_rm;
            } else if (fp_op == 4 || fp_op == 5) {
                d.writes_frd = true;
                d.use_frs1 = true;
                d.use_frs2 = true;
                d.legal = d.legal && (fp_op == 4 ? (f3 <= 2) : (f3 <= 1));
            } else if (fp_op == 8) {
                d.writes_frd = true;
                d.use_frs1 = true;
                d.legal = d.legal && valid_rm &&
                          ((f7 == 0x20 && d.rs2 == 1) || (f7 == 0x21 && d.rs2 == 0));
            } else if (fp_op == 20) {
                d.writes_rd = true;
                d.use_frs1 = true;
                d.use_frs2 = true;
                d.legal = d.legal && (f3 <= 2);
            } else if (fp_op == 24) {
                d.writes_rd = true;
                d.use_frs1 = true;
                d.legal = d.legal && (d.rs2 <= 3) && valid_rm;
            } else if (fp_op == 26) {
                d.writes_frd = true;
                d.use_rs1 = true;
                d.legal = d.legal && (d.rs2 <= 3) && valid_rm;
            } else if (fp_op == 28) {
                d.writes_rd = true;
                d.use_frs1 = true;
                d.legal = d.legal && (d.rs2 == 0) && (f3 <= 1);
            } else if (fp_op == 30) {
                d.writes_frd = true;
                d.use_rs1 = true;
                d.legal = d.legal && (d.rs2 == 0) && (f3 == 0);
            } else {
                d.legal = false;
            }
        } else if (op == 0x13 || op == 0x1b || op == 0x33 || op == 0x3b) {
            d.writes_rd = true;
            d.use_rs1 = true;
            d.use_imm = !bit(ins[5]);
            d.use_rs2 = bit(ins[5]);
            d.word_op = bit(ins[3]);
            if (f3 <= 7) {
                static const unsigned alu_ops[8] = {ADD, SLL, SLT, SLTU, XOR_, SRL, OR_, AND_};
                d.alu_op = u4(alu_ops[f3.to_uint()]);
            }
            if (d.word_op && !(f3 == 0 || f3 == 1 || f3 == 5)) d.legal = false;
            if (d.use_imm) {
                if (f3 == 1 || f3 == 5) {
                    d.imm = d.word_op ? u64(ins.range(24, 20)) : u64(ins.range(25, 20));
                    if (f3 == 1) {
                        d.legal = d.word_op ? (f7 == 0) : (ins.range(31, 26) == 0);
                    } else {
                        d.alu_op = bit(ins[30]) ? u4(SRA) : u4(SRL);
                        d.legal = d.word_op ? (f7 == 0 || f7 == 0x20)
                                            : (ins.range(31, 26) == 0 || ins.range(31, 26) == 0x10);
                    }
                }
            } else if (f7 == 1) {
                d.is_muldiv = true;
                d.muldiv_op = u4(u4(1) + f3);
                d.legal = !d.word_op || f3 == 0 || f3 >= 4;
            } else if (f7 == 0x20) {
                d.legal = (f3 == 0 || f3 == 5);
                d.alu_op = (f3 == 0) ? u4(SUB) : u4(SRA);
            } else if (f7 != 0) {
                d.legal = false;
            }
        } else if (op == 0x73) {
            d.is_fp_csr = true;
            d.writes_rd = true;
            d.use_rs1 = (f3 >= 1) && (f3 <= 3);
            d.legal = (f3 != 0) && (f3 != 4) && (ins.range(31, 20) >= 1) &&
                      (ins.range(31, 20) <= 3);
        } else if (op == 0x0f) {
            d.is_fence = true;
            d.legal = (f3 == 0) && (d.rd == 0) && (d.rs1 == 0);
        } else {
            d.legal = false;
        }
        if (!d.legal) {
            d.writes_rd = false;
            d.writes_frd = false;
            d.use_rs1 = false;
            d.use_rs2 = false;
            d.use_frs1 = false;
            d.use_frs2 = false;
            d.use_frs3 = false;
            d.is_load = false;
            d.is_store = false;
            d.is_muldiv = false;
            d.is_fpu = false;
            d.is_float_mem = false;
            d.is_fp_csr = false;
        }
        return d;
    }

    static u64 alu(const decoded_t& d, const u64& a, const u64& b) {
        const unsigned sh = d.word_op ? b.range(4, 0).to_uint() : b.range(5, 0).to_uint();
        u64 r{0};
        switch (d.alu_op.to_uint()) {
            case ADD: r = u64(a + b); break;
            case SUB: r = u64(a - b); break;
            case SLL: r = u64(a << sh); break;
            case SLT: r = u64((sc_dt::sc_int<64>(a) < sc_dt::sc_int<64>(b)) ? 1 : 0); break;
            case SLTU: r = u64((a < b) ? 1 : 0); break;
            case XOR_: r = u64(a ^ b); break;
            case OR_: r = u64(a | b); break;
            case AND_: r = u64(a & b); break;
            case SRL: r = d.word_op ? u64(u64(a.range(31, 0)) >> sh) : u64(a >> sh); break;
            case SRA:
                r = d.word_op
                        ? sext32(u32(sc_dt::sc_int<32>(a.range(31, 0)) >> sh))
                        : u64(sc_dt::sc_int<64>(a) >> sh);
                break;
            default: r = u64(0); break;
        }
        return d.word_op ? sext32(u32(r.range(31, 0))) : r;
    }

    static result_t execute(const idex_t& id, const u64& a, const u64& b) {
        result_t e{};
        e.valid = id.valid;
        e.pc = id.pc;
        e.inst = id.dec.inst;
        e.writes_rd = id.dec.writes_rd;
        e.writes_frd = id.dec.writes_frd;
        e.rd = id.dec.rd;
        e.is_load = id.dec.is_load;
        e.is_store = id.dec.is_store;
        e.is_float_mem = id.dec.is_float_mem;
        e.mem_width = id.dec.mem_width;
        e.mem_unsigned = id.dec.mem_unsigned;
        e.mem_addr = u64(a + id.dec.imm);
        e.store_data = b;
        if (!id.dec.legal) {
            e.error = true;
            e.error_code = u3(1);
            e.error_value = u64(id.dec.inst);
        } else if (id.dec.is_lui) {
            e.result = id.dec.imm;
        } else if (id.dec.is_auipc) {
            e.result = u64(id.pc + id.dec.imm);
        } else if (id.dec.is_jal || id.dec.is_jalr) {
            e.result = u64(id.pc + 4);
        } else if (id.dec.is_load || id.dec.is_store) {
            const u64 mask = u64(u64(e.mem_width) - 1);
            if (u64(e.mem_addr & mask) != 0) {
                e.error = true;
                e.error_code = u3(id.dec.is_load ? 3 : 4);
                e.error_value = e.mem_addr;
            }
        } else if (!id.dec.is_branch && !id.dec.is_fence) {
            e.result = alu(id.dec, a, id.dec.use_imm ? id.dec.imm : b);
        }
        if (e.error) {
            e.writes_rd = false;
            e.writes_frd = false;
        }
        return e;
    }

    static u64 forward_value(const u64& original, bool used, bool floating, const u5& rs,
                             const result_t& ex, const result_t& wb) {
        if (!used || (!floating && rs == 0)) return u64(0);
        if (ex.valid && !ex.error && !ex.is_load && ex.rd == rs &&
            (floating ? ex.writes_frd : ex.writes_rd))
            return ex.result;
        if (wb.valid && !wb.error && wb.rd == rs && (floating ? wb.writes_frd : wb.writes_rd))
            return wb.result;
        return original;
    }

    // ---------------------------------------------------------------- comb
    void comb() {
        lhs = forward_value(id_ex.rs1_value, id_ex.dec.use_rs1, false, id_ex.dec.rs1, ex_mem,
                            mem_wb);
        rhs = forward_value(id_ex.rs2_value, id_ex.dec.use_rs2, false, id_ex.dec.rs2, ex_mem,
                            mem_wb);
        frs1 = forward_value(id_ex.frs1_value, id_ex.dec.use_frs1, true, id_ex.dec.rs1, ex_mem,
                             mem_wb);
        frs2 = forward_value(id_ex.frs2_value, id_ex.dec.use_frs2, true, id_ex.dec.rs2, ex_mem,
                             mem_wb);
        frs3 = forward_value(id_ex.frs3_value, id_ex.dec.use_frs3, true, id_ex.dec.frs3, ex_mem,
                             mem_wb);

        // Next-state flow follows WB -> MEM -> EX -> ID -> IF. These are
        // combinational decisions on OLD stage registers, not same-cycle bypass
        // through multiple pipeline stages.
        next_pc = fetch_pc;
        next_if = if_id;
        next_id = id_ex;
        next_ex = result_t{};
        next_wb = result_t{};
        forwarded_fflags = fflags;
        forwarded_frm = frm;
        if (mem_wb.valid && !mem_wb.error) {
            forwarded_fflags =
                mem_wb.writes_fflags ? mem_wb.new_fflags : u5(forwarded_fflags | mem_wb.fflags);
            if (mem_wb.writes_frm) forwarded_frm = mem_wb.new_frm;
        }
        if (ex_mem.valid && !ex_mem.error) {
            forwarded_fflags =
                ex_mem.writes_fflags ? ex_mem.new_fflags : u5(forwarded_fflags | ex_mem.fflags);
            if (ex_mem.writes_frm) forwarded_frm = ex_mem.new_frm;
        }

        c_dmem_valid = ex_mem.valid && !ex_mem.error && (ex_mem.is_load || ex_mem.is_store);
        c_dmem_addr = u64(ex_mem.mem_addr.range(63, 3)) << 3;
        c_dmem_write = ex_mem.is_store;
        const unsigned lane_shift = ex_mem.mem_addr.range(2, 0).to_uint();
        // Byte lane position in bits, as in the RTL's {addr[2:0],3'b000}.
        const unsigned lane_bits = lane_shift * 8;
        c_dmem_wdata = u64(ex_mem.store_data << lane_bits);
        const u8 base_mask = (ex_mem.mem_width == 8)
                                 ? u8(0xff)
                                 : u8(u8(u8(1) << ex_mem.mem_width.to_uint()) - 1);
        c_dmem_wmask = ex_mem.is_store ? u8(base_mask << lane_shift) : u8(0);
        const u64 lane_data = u64(dmem_rdata.read() >> lane_bits);
        const bool memory_stall = c_dmem_valid && !dmem_ready.read();
        if (ex_mem.valid) {
            if (memory_stall) {
                next_ex = ex_mem;
            } else {
                next_wb = ex_mem;
                if (c_dmem_valid && ex_mem.is_load) {
                    if (ex_mem.is_float_mem) {
                        next_wb.result = (ex_mem.mem_width == 4)
                                             ? u64(u64(lane_data.range(31, 0)) |
                                                   u64(0xffffffff00000000ull))
                                             : lane_data;
                    } else {
                        switch (ex_mem.mem_width.to_uint()) {
                            case 1: {
                                const bool sign = !ex_mem.mem_unsigned && bit(lane_data[7]);
                                next_wb.result = u64((sign ? u64(0xffffffffffffff00ull) : u64(0)) |
                                                     u64(lane_data.range(7, 0)));
                                break;
                            }
                            case 2: {
                                const bool sign = !ex_mem.mem_unsigned && bit(lane_data[15]);
                                next_wb.result =
                                    u64((sign ? u64(0xffffffffffff0000ull) : u64(0)) |
                                        u64(lane_data.range(15, 0)));
                                break;
                            }
                            case 4: {
                                const bool sign = !ex_mem.mem_unsigned && bit(lane_data[31]);
                                next_wb.result =
                                    u64((sign ? u64(0xffffffff00000000ull) : u64(0)) |
                                        u64(lane_data.range(31, 0)));
                                break;
                            }
                            default: next_wb.result = lane_data; break;
                        }
                    }
                }
            }
        }

        c_redirect = false;
        bp_update_valid.write(false);
        c_branch_taken = false;
        c_branch_target = fetch_pc;
        c_actual_pc = fetch_pc;
        mdu_in.write(false);
        mdu_out.write(false);
        fpu_in.write(false);
        fpu_out.write(false);
        u64 csr_old{0}, csr_source{0}, csr_new{0};
        bool csr_write = false;

        if (!memory_stall && id_ex.valid) {
            if (id_ex.dec.is_muldiv && id_ex.dec.legal) {
                mdu_out.write(muldiv_busy.read());
                mdu_in.write(!muldiv_busy.read());
                if (muldiv_busy.read() && mdu_out_ready.read()) {
                    next_ex = execute(id_ex, lhs, rhs);
                    next_ex.result = mdu_result.read();
                    next_id = idex_t{};
                }
            } else if (id_ex.dec.is_fpu && id_ex.dec.legal) {
                fpu_out.write(fpu_busy.read());
                if (fpu_busy.read() && fpu_out_ready.read()) {
                    next_ex = execute(id_ex, lhs, rhs);
                    next_ex.result = fpu_result.read();
                    next_ex.fflags = fpu_flags.read();
                    next_id = idex_t{};
                } else if (!fpu_busy.read()) {
                    if (id_ex.dec.inst.range(14, 12) == 7 && forwarded_frm > 4) {
                        next_ex = execute(id_ex, lhs, rhs);
                        next_ex.error = true;
                        next_ex.error_code = u3(1);
                        next_ex.error_value = u64(id_ex.dec.inst);
                        next_ex.writes_rd = false;
                        next_ex.writes_frd = false;
                        next_id = idex_t{};
                    } else {
                        fpu_in.write(true);
                    }
                }
            } else {
                next_ex = execute(id_ex, lhs, id_ex.dec.use_frs2 ? frs2 : rhs);
                next_id = idex_t{};
                if (id_ex.dec.legal && id_ex.dec.is_fp_csr) {
                    const unsigned csr = id_ex.dec.inst.range(31, 20).to_uint();
                    if (csr == 1) {
                        csr_old = u64(forwarded_fflags);
                    } else if (csr == 2) {
                        csr_old = u64(forwarded_frm);
                    } else {
                        csr_old = u64((u64(forwarded_frm) << 5) | u64(forwarded_fflags));
                    }
                    csr_source = bit(id_ex.dec.inst[14]) ? u64(id_ex.dec.rs1) : lhs;
                    const unsigned csr_op = id_ex.dec.inst.range(13, 12).to_uint();
                    csr_write = (csr_op == 1) || (csr_source != 0);
                    if (csr_op == 2) csr_new = u64(csr_old | csr_source);
                    else if (csr_op == 3) csr_new = u64(csr_old & u64(~csr_source));
                    else csr_new = csr_source;
                    next_ex.result = csr_old;
                    if (csr_write && csr != 2) {
                        next_ex.writes_fflags = true;
                        next_ex.new_fflags = u5(csr_new.range(4, 0));
                    }
                    if (csr_write && csr != 1) {
                        next_ex.writes_frm = true;
                        next_ex.new_frm =
                            u3((csr == 3) ? csr_new.range(7, 5) : csr_new.range(2, 0));
                    }
                }
                if (id_ex.dec.legal &&
                    (id_ex.dec.is_jal || id_ex.dec.is_jalr || id_ex.dec.is_branch)) {
                    c_branch_taken = id_ex.dec.is_jal || id_ex.dec.is_jalr;
                    if (id_ex.dec.is_branch) {
                        switch (id_ex.dec.branch_op.to_uint()) {
                            case 0: c_branch_taken = (lhs == rhs); break;
                            case 1: c_branch_taken = (lhs != rhs); break;
                            case 4:
                                c_branch_taken =
                                    (sc_dt::sc_int<64>(lhs) < sc_dt::sc_int<64>(rhs));
                                break;
                            case 5:
                                c_branch_taken =
                                    (sc_dt::sc_int<64>(lhs) >= sc_dt::sc_int<64>(rhs));
                                break;
                            case 6: c_branch_taken = (lhs < rhs); break;
                            case 7: c_branch_taken = (lhs >= rhs); break;
                            default: c_branch_taken = false; break;
                        }
                    }
                    c_branch_target = id_ex.dec.is_jalr
                                          ? u64(u64(lhs + id_ex.dec.imm) & u64(~0ull << 1))
                                          : u64(id_ex.pc + id_ex.dec.imm);
                    if (c_branch_taken && c_branch_target.range(1, 0) != 0) {
                        next_ex.error = true;
                        next_ex.writes_rd = false;
                        next_ex.error_code = u3(2);
                        next_ex.error_value = c_branch_target;
                    } else {
                        c_actual_pc = c_branch_taken ? c_branch_target : u64(id_ex.pc + 4);
                        bp_update_valid.write(true);
                        c_redirect = (c_actual_pc != id_ex.predicted_next_pc);
                    }
                }
            }
        }

        decoded = decode(if_id.inst);
        const bool load_hazard =
            id_ex.valid && id_ex.dec.legal && id_ex.dec.is_load &&
            ((id_ex.dec.writes_rd && id_ex.dec.rd != 0 &&
              ((decoded.use_rs1 && decoded.rs1 == id_ex.dec.rd) ||
               (decoded.use_rs2 && decoded.rs2 == id_ex.dec.rd))) ||
             (id_ex.dec.writes_frd &&
              ((decoded.use_frs1 && decoded.rs1 == id_ex.dec.rd) ||
               (decoded.use_frs2 && decoded.rs2 == id_ex.dec.rd) ||
               (decoded.use_frs3 && decoded.frs3 == id_ex.dec.rd))));

        if (memory_stall) {
            next_if = if_id;
            next_id = id_ex;
            next_pc = fetch_pc;
            // WB still retires while MEM is blocked. Preserve its bypass before
            // that producer disappears from the pipeline: this fixes the stale
            // ID operand corner case of the VUL reference's stall path without
            // changing zero-wait pipeline timing.
            next_id.rs1_value = lhs;
            next_id.rs2_value = rhs;
            next_id.frs1_value = frs1;
            next_id.frs2_value = frs2;
            next_id.frs3_value = frs3;
        } else if (c_redirect) {
            next_if = ifid_t{};
            next_id = idex_t{};
            next_pc = c_actual_pc;
        } else if (!next_id.valid && if_id.valid && !load_hazard) {
            next_id = idex_t{};
            next_id.valid = true;
            next_id.pc = if_id.pc;
            next_id.predicted_next_pc = if_id.predicted_next_pc;
            next_id.prediction_hit = if_id.prediction_hit;
            next_id.dec = decoded;
            next_id.rs1_value =
                (decoded.rs1 == 0) ? u64(0) : st_registers[decoded.rs1.to_uint()];
            next_id.rs2_value =
                (decoded.rs2 == 0) ? u64(0) : st_registers[decoded.rs2.to_uint()];
            next_id.frs1_value = st_float_registers[decoded.rs1.to_uint()];
            next_id.frs2_value = st_float_registers[decoded.rs2.to_uint()];
            next_id.frs3_value = st_float_registers[decoded.frs3.to_uint()];
            if (mem_wb.valid && !mem_wb.error) {
                if (mem_wb.writes_rd && mem_wb.rd != 0) {
                    if (decoded.use_rs1 && decoded.rs1 == mem_wb.rd)
                        next_id.rs1_value = mem_wb.result;
                    if (decoded.use_rs2 && decoded.rs2 == mem_wb.rd)
                        next_id.rs2_value = mem_wb.result;
                }
                if (mem_wb.writes_frd) {
                    if (decoded.use_frs1 && decoded.rs1 == mem_wb.rd)
                        next_id.frs1_value = mem_wb.result;
                    if (decoded.use_frs2 && decoded.rs2 == mem_wb.rd)
                        next_id.frs2_value = mem_wb.result;
                    if (decoded.use_frs3 && decoded.frs3 == mem_wb.rd)
                        next_id.frs3_value = mem_wb.result;
                }
            }
            next_if = ifid_t{};
        }

        const bool ifetch_valid_now = !memory_stall && !c_redirect && !next_if.valid;
        if (ifetch_valid_now) {
            next_if.valid = true;
            next_if.pc = fetch_pc;
            next_if.predicted_next_pc = bp_predicted_next_pc.read();
            next_if.prediction_hit = bp_predicted_hit.read();
            next_if.inst = u32(ifetch_inst.read());
            next_pc = bp_predicted_next_pc.read();
        }

        // ------------------------------------------------------- port drives
        bp_predict_pc.write(fetch_pc);
        bp_update_pc.write(id_ex.pc);
        bp_update_target.write(c_branch_target);
        bp_update_actual_next_pc.write(c_actual_pc);
        bp_update_predicted_next_pc.write(id_ex.predicted_next_pc);
        bp_update_predicted_hit.write(id_ex.prediction_hit);
        bp_update_conditional.write(id_ex.dec.is_branch);
        bp_update_taken.write(c_branch_taken);

        mdu_op.write(id_ex.dec.muldiv_op);
        mdu_word.write(id_ex.dec.word_op);
        mdu_lhs.write(lhs);
        mdu_rhs.write(rhs);

        fpu_inst.write(id_ex.dec.inst);
        fpu_rs1.write(id_ex.dec.use_frs1 ? frs1 : lhs);
        fpu_rs2.write(frs2);
        fpu_rs3.write(frs3);
        fpu_frm.write(u8(forwarded_frm));

        ifetch_valid.write(ifetch_valid_now);
        ifetch_addr.write(fetch_pc);
        next_fetch_pc.write(fetch_pc);
        dmem_valid.write(c_dmem_valid);
        dmem_write.write(c_dmem_write);
        dmem_addr.write(c_dmem_addr);
        dmem_wdata.write(c_dmem_wdata);
        dmem_wmask.write(c_dmem_wmask);
        cycle_count.write(st_cycle_count);
        instret_count.write(st_instret_count);
        if (cfg_export_regfile) {
            for (unsigned i = 0; i < 32; ++i) {
                registers[i].write(st_registers[i]);
                float_registers[i].write(st_float_registers[i]);
            }
        }
        fflags.write(st_fflags);
        frm.write(st_frm);
        pipeline_valid.write(u4((u4(mem_wb.valid ? 1 : 0) << 3) |
                                (u4(ex_mem.valid ? 1 : 0) << 2) |
                                (u4(id_ex.valid ? 1 : 0) << 1) |
                                u4(if_id.valid ? 1 : 0)));
        error_pending.write(mem_wb.valid && mem_wb.error);
        error_code.write(mem_wb.error_code);
        error_pc.write(mem_wb.pc);
        error_value.write(mem_wb.error_value);
        error_inst.write(mem_wb.inst);
    }

    // ---------------------------------------------------------------- seq
    void seq() {
        if (!rstn.read()) {
            st_cycle_count = u64(0);
            st_instret_count = u64(0);
            fetch_pc = u64(cfg_reset_pc);
            if_id = ifid_t{};
            id_ex = idex_t{};
            ex_mem = result_t{};
            mem_wb = result_t{};
            st_fflags = u5(0);
            st_frm = u3(0);
            for (unsigned i = 0; i < 32; ++i) {
                st_registers[i] = u64(0);
                st_float_registers[i] = u64(0);
            }
        } else {
            // `result_t wb = mem_wb` mirrors the RTL's nonblocking reads: the
            // retiring instruction is the one that was already in MEM/WB.
            const result_t wb = mem_wb;
            st_cycle_count = u64(st_cycle_count + 1);
            fetch_pc = next_pc;
            if_id = next_if;
            id_ex = next_id;
            ex_mem = next_ex;
            mem_wb = next_wb;
            if (wb.valid && !wb.error) {
                st_instret_count = u64(st_instret_count + 1);
                if (wb.writes_rd && wb.rd != 0) st_registers[wb.rd.to_uint()] = wb.result;
                if (wb.writes_frd) st_float_registers[wb.rd.to_uint()] = wb.result;
                st_fflags = wb.writes_fflags ? wb.new_fflags : u5(st_fflags | wb.fflags);
                if (wb.writes_frm) st_frm = wb.new_frm;
            }
        }
    }

    // ------------------------------------------------------------ registers
    ifid_t if_id{}, next_if{};
    idex_t id_ex{}, next_id{};
    result_t ex_mem{}, mem_wb{}, next_ex{}, next_wb{};
    decoded_t decoded{};
    u64 fetch_pc{0}, next_pc{0};
    u64 st_registers[32]{}, st_float_registers[32]{};
    u5 st_fflags{0};
    u3 st_frm{0};
    u64 st_cycle_count{0}, st_instret_count{0};

    // ------------------------------------------------------ combinational
    u64 lhs{0}, rhs{0}, frs1{0}, frs2{0}, frs3{0};
    u5 forwarded_fflags{0};
    u3 forwarded_frm{0};
    bool c_dmem_valid{false}, c_dmem_write{false};
    u64 c_dmem_addr{0}, c_dmem_wdata{0};
    u8 c_dmem_wmask{0};
    bool c_redirect{false}, c_branch_taken{false};
    u64 c_branch_target{0}, c_actual_pc{0};

    // ------------------------------------------------- child interconnect
    sc_core::sc_signal<u64> bp_predict_pc{"bp_predict_pc"};
    sc_core::sc_signal<u64> bp_predicted_next_pc{"bp_predicted_next_pc"};
    sc_core::sc_signal<bool> bp_predicted_hit{"bp_predicted_hit"};
    sc_core::sc_signal<bool> bp_predicted_taken{"bp_predicted_taken"};
    sc_core::sc_signal<bool> bp_update_valid{"bp_update_valid"};
    sc_core::sc_signal<u64> bp_update_pc{"bp_update_pc"};
    sc_core::sc_signal<u64> bp_update_target{"bp_update_target"};
    sc_core::sc_signal<u64> bp_update_actual_next_pc{"bp_update_actual_next_pc"};
    sc_core::sc_signal<u64> bp_update_predicted_next_pc{"bp_update_predicted_next_pc"};
    sc_core::sc_signal<bool> bp_update_predicted_hit{"bp_update_predicted_hit"};
    sc_core::sc_signal<bool> bp_update_conditional{"bp_update_conditional"};
    sc_core::sc_signal<bool> bp_update_taken{"bp_update_taken"};

    sc_core::sc_signal<bool> mdu_in{"mdu_in"};
    sc_core::sc_signal<bool> mdu_in_ready{"mdu_in_ready"};
    sc_core::sc_signal<u4> mdu_op{"mdu_op"};
    sc_core::sc_signal<bool> mdu_word{"mdu_word"};
    sc_core::sc_signal<u64> mdu_lhs{"mdu_lhs"};
    sc_core::sc_signal<u64> mdu_rhs{"mdu_rhs"};
    sc_core::sc_signal<bool> mdu_out{"mdu_out"};
    sc_core::sc_signal<bool> mdu_out_ready{"mdu_out_ready"};
    sc_core::sc_signal<u64> mdu_result{"mdu_result"};

    sc_core::sc_signal<bool> fpu_in{"fpu_in"};
    sc_core::sc_signal<bool> fpu_in_ready{"fpu_in_ready"};
    sc_core::sc_signal<u32> fpu_inst{"fpu_inst"};
    sc_core::sc_signal<u64> fpu_rs1{"fpu_rs1"};
    sc_core::sc_signal<u64> fpu_rs2{"fpu_rs2"};
    sc_core::sc_signal<u64> fpu_rs3{"fpu_rs3"};
    sc_core::sc_signal<u8> fpu_frm{"fpu_frm"};
    sc_core::sc_signal<bool> fpu_out{"fpu_out"};
    sc_core::sc_signal<bool> fpu_out_ready{"fpu_out_ready"};
    sc_core::sc_signal<u64> fpu_result{"fpu_result"};
    sc_core::sc_signal<u5> fpu_flags{"fpu_flags"};
};

#endif  // SCSRC_CORE_CORE_H
