#pragma once

#include <defhelper.hpp>

#include "header.hpp"
#include "BranchPredictor.hpp"
#include "MDU.hpp"
#include "FPU.hpp"

INTERFACE() {
    PARAMETER(RESET_PC, 0);
    PARAMETER(ENABLE_BRANCH_PREDICTOR, 1);

    REQUEST(ifetch, ARG(uint64_t) addr, RESP(uint32_t) inst);
    REQUEST(dmem, handshake=1,
        ARG(uint64_t) addr,
        ARG(bool) write,
        ARG(uint64_t) wdata,
        ARG(uint8_t) wmask,
        RESP(uint64_t) rdata);
}

HELPER() {
inline uint64_t core_sign_extend(uint64_t value, uint32_t bits) {
    uint64_t mask = (1ULL << bits) - 1ULL;
    uint64_t sign = 1ULL << (bits - 1U);
    value &= mask;
    return ((value & sign) != 0ULL) ? (value | ~mask) : value;
}

inline uint64_t core_sign_extend_32(uint64_t value) {
    return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(value & 0xffffffffULL)));
}

inline CoreDecodedInst core_decoded_default(uint32_t inst) {
    CoreDecodedInst d;
    d.legal = true;
    d.writes_rd = false;
    d.writes_frd = false;
    d.use_rs1 = false;
    d.use_rs2 = false;
    d.use_frs1 = false;
    d.use_frs2 = false;
    d.use_frs3 = false;
    d.use_imm = false;
    d.word_op = false;
    d.is_lui = false;
    d.is_auipc = false;
    d.is_jal = false;
    d.is_jalr = false;
    d.is_branch = false;
    d.is_load = false;
    d.is_store = false;
    d.is_fence = false;
    d.is_muldiv = false;
    d.is_fpu = false;
    d.is_float_mem = false;
    d.is_fp_csr = false;
    d.rd = static_cast<uint8_t>((inst >> 7) & 0x1fU);
    d.rs1 = static_cast<uint8_t>((inst >> 15) & 0x1fU);
    d.rs2 = static_cast<uint8_t>((inst >> 20) & 0x1fU);
    d.frs3 = static_cast<uint8_t>((inst >> 27) & 0x1fU);
    d.alu_op = static_cast<uint8_t>(CORE_ALU_ADD);
    d.branch_op = static_cast<uint8_t>(CORE_BR_NONE);
    d.mem_width = 8U;
    d.mem_unsigned = false;
    d.muldiv_op = static_cast<uint8_t>(CORE_MDU_NONE);
    d.inst = inst;
    d.imm = 0;
    return d;
}

inline bool core_valid_fp_rm(Int<3> rm) {
    return rm <= 4U || rm == 7U;
}

inline CoreDecodedInst core_decode(uint32_t inst) {
    CoreDecodedInst d = core_decoded_default(inst);
    Int<7> opcode = inst & 0x7fU;
    Int<3> funct3 = (inst >> 12) & 0x7U;
    Int<7> funct7 = (inst >> 25) & 0x7fU;
    Int<6> funct6 = (inst >> 26) & 0x3fU;

    if (opcode == 0x37U) {
        d.is_lui = true;
        d.writes_rd = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst & 0xfffff000U), 32);
    } else if (opcode == 0x17U) {
        d.is_auipc = true;
        d.writes_rd = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst & 0xfffff000U), 32);
    } else if (opcode == 0x6fU) {
        uint64_t imm = (((static_cast<uint64_t>(inst) >> 31) & 1ULL) << 20) |
                       (((static_cast<uint64_t>(inst) >> 12) & 0xffULL) << 12) |
                       (((static_cast<uint64_t>(inst) >> 20) & 1ULL) << 11) |
                       (((static_cast<uint64_t>(inst) >> 21) & 0x3ffULL) << 1);
        d.is_jal = true;
        d.writes_rd = true;
        d.imm = core_sign_extend(imm, 21);
    } else if (opcode == 0x67U && funct3 == 0U) {
        d.is_jalr = true;
        d.writes_rd = true;
        d.use_rs1 = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst >> 20), 12);
    } else if (opcode == 0x63U) {
        uint64_t imm = (((static_cast<uint64_t>(inst) >> 31) & 1ULL) << 12) |
                       (((static_cast<uint64_t>(inst) >> 7) & 1ULL) << 11) |
                       (((static_cast<uint64_t>(inst) >> 25) & 0x3fULL) << 5) |
                       (((static_cast<uint64_t>(inst) >> 8) & 0xfULL) << 1);
        d.is_branch = true;
        d.use_rs1 = true;
        d.use_rs2 = true;
        d.imm = core_sign_extend(imm, 13);
        if (funct3 == 0U) d.branch_op = static_cast<uint8_t>(CORE_BR_EQ);
        else if (funct3 == 1U) d.branch_op = static_cast<uint8_t>(CORE_BR_NE);
        else if (funct3 == 4U) d.branch_op = static_cast<uint8_t>(CORE_BR_LT);
        else if (funct3 == 5U) d.branch_op = static_cast<uint8_t>(CORE_BR_GE);
        else if (funct3 == 6U) d.branch_op = static_cast<uint8_t>(CORE_BR_LTU);
        else if (funct3 == 7U) d.branch_op = static_cast<uint8_t>(CORE_BR_GEU);
        else d.legal = false;
    } else if (opcode == 0x07U) {
        d.is_load = true;
        d.is_float_mem = true;
        d.writes_frd = true;
        d.use_rs1 = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst >> 20), 12);
        if (funct3 == 2U) d.mem_width = 4U;
        else if (funct3 == 3U) d.mem_width = 8U;
        else d.legal = false;
    } else if (opcode == 0x27U) {
        uint64_t imm = ((static_cast<uint64_t>(inst >> 25) & 0x7fULL) << 5) |
                       (static_cast<uint64_t>(inst >> 7) & 0x1fULL);
        d.is_store = true;
        d.is_float_mem = true;
        d.use_rs1 = true;
        d.use_frs2 = true;
        d.imm = core_sign_extend(imm, 12);
        if (funct3 == 2U) d.mem_width = 4U;
        else if (funct3 == 3U) d.mem_width = 8U;
        else d.legal = false;
    } else if (opcode == 0x43U || opcode == 0x47U ||
               opcode == 0x4bU || opcode == 0x4fU) {
        Int<2> fmt = (inst >> 25) & 3U;
        d.is_fpu = true;
        d.writes_frd = true;
        d.use_frs1 = true;
        d.use_frs2 = true;
        d.use_frs3 = true;
        if ((fmt != 0U && fmt != 1U) || !core_valid_fp_rm(funct3)) d.legal = false;
    } else if (opcode == 0x53U) {
        Int<5> operation = funct7 >> 2;
        Int<2> fmt = funct7 & 3U;
        bool fp_format = fmt == 0U || fmt == 1U;
        Int<5> rs2_field = (inst >> 20) & 0x1fU;
        d.is_fpu = true;
        if (!fp_format) {
            d.legal = false;
        } else if (operation <= 3U) {
            d.writes_frd = true;
            d.use_frs1 = true;
            d.use_frs2 = true;
            if (!core_valid_fp_rm(funct3)) d.legal = false;
        } else if (operation == 0x0bU) {
            d.writes_frd = true;
            d.use_frs1 = true;
            if (rs2_field != 0U || !core_valid_fp_rm(funct3)) d.legal = false;
        } else if (operation == 0x04U) {
            d.writes_frd = true;
            d.use_frs1 = true;
            d.use_frs2 = true;
            if (funct3 > 2U) d.legal = false;
        } else if (operation == 0x05U) {
            d.writes_frd = true;
            d.use_frs1 = true;
            d.use_frs2 = true;
            if (funct3 > 1U) d.legal = false;
        } else if (operation == 0x08U) {
            d.writes_frd = true;
            d.use_frs1 = true;
            bool conversion_pair = (funct7 == 0x20U && rs2_field == 1U) ||
                                   (funct7 == 0x21U && rs2_field == 0U);
            if (!conversion_pair || !core_valid_fp_rm(funct3)) d.legal = false;
        } else if (operation == 0x14U) {
            d.writes_rd = true;
            d.use_frs1 = true;
            d.use_frs2 = true;
            if (funct3 > 2U) d.legal = false;
        } else if (operation == 0x18U) {
            d.writes_rd = true;
            d.use_frs1 = true;
            if (rs2_field > 3U || !core_valid_fp_rm(funct3)) d.legal = false;
        } else if (operation == 0x1aU) {
            d.writes_frd = true;
            d.use_rs1 = true;
            if (rs2_field > 3U || !core_valid_fp_rm(funct3)) d.legal = false;
        } else if (operation == 0x1cU) {
            d.writes_rd = true;
            d.use_frs1 = true;
            if (rs2_field != 0U || funct3 > 1U) d.legal = false;
        } else if (operation == 0x1eU) {
            d.writes_frd = true;
            d.use_rs1 = true;
            if (rs2_field != 0U || funct3 != 0U) d.legal = false;
        } else {
            d.legal = false;
        }
    } else if (opcode == 0x03U) {
        d.is_load = true;
        d.writes_rd = true;
        d.use_rs1 = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst >> 20), 12);
        if (funct3 == 0U) d.mem_width = 1U;
        else if (funct3 == 1U) d.mem_width = 2U;
        else if (funct3 == 2U) d.mem_width = 4U;
        else if (funct3 == 3U) d.mem_width = 8U;
        else if (funct3 == 4U) { d.mem_width = 1U; d.mem_unsigned = true; }
        else if (funct3 == 5U) { d.mem_width = 2U; d.mem_unsigned = true; }
        else if (funct3 == 6U) { d.mem_width = 4U; d.mem_unsigned = true; }
        else d.legal = false;
    } else if (opcode == 0x23U) {
        uint64_t imm = ((static_cast<uint64_t>(inst >> 25) & 0x7fULL) << 5) |
                       (static_cast<uint64_t>(inst >> 7) & 0x1fULL);
        d.is_store = true;
        d.use_rs1 = true;
        d.use_rs2 = true;
        d.imm = core_sign_extend(imm, 12);
        if (funct3 == 0U) d.mem_width = 1U;
        else if (funct3 == 1U) d.mem_width = 2U;
        else if (funct3 == 2U) d.mem_width = 4U;
        else if (funct3 == 3U) d.mem_width = 8U;
        else d.legal = false;
    } else if (opcode == 0x13U) {
        d.writes_rd = true;
        d.use_rs1 = true;
        d.use_imm = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst >> 20), 12);
        if (funct3 == 0U) d.alu_op = static_cast<uint8_t>(CORE_ALU_ADD);
        else if (funct3 == 2U) d.alu_op = static_cast<uint8_t>(CORE_ALU_SLT);
        else if (funct3 == 3U) d.alu_op = static_cast<uint8_t>(CORE_ALU_SLTU);
        else if (funct3 == 4U) d.alu_op = static_cast<uint8_t>(CORE_ALU_XOR);
        else if (funct3 == 6U) d.alu_op = static_cast<uint8_t>(CORE_ALU_OR);
        else if (funct3 == 7U) d.alu_op = static_cast<uint8_t>(CORE_ALU_AND);
        else if (funct3 == 1U && funct6 == 0U) {
            d.alu_op = static_cast<uint8_t>(CORE_ALU_SLL);
            d.imm = static_cast<uint64_t>((inst >> 20) & 0x3fU);
        } else if (funct3 == 5U && funct6 == 0U) {
            d.alu_op = static_cast<uint8_t>(CORE_ALU_SRL);
            d.imm = static_cast<uint64_t>((inst >> 20) & 0x3fU);
        } else if (funct3 == 5U && funct6 == 0x10U) {
            d.alu_op = static_cast<uint8_t>(CORE_ALU_SRA);
            d.imm = static_cast<uint64_t>((inst >> 20) & 0x3fU);
        } else d.legal = false;
    } else if (opcode == 0x1bU) {
        d.writes_rd = true;
        d.use_rs1 = true;
        d.use_imm = true;
        d.word_op = true;
        d.imm = core_sign_extend(static_cast<uint64_t>(inst >> 20), 12);
        if (funct3 == 0U) d.alu_op = static_cast<uint8_t>(CORE_ALU_ADD);
        else if (funct3 == 1U && funct7 == 0U) {
            d.alu_op = static_cast<uint8_t>(CORE_ALU_SLL);
            d.imm = static_cast<uint64_t>((inst >> 20) & 0x1fU);
        } else if (funct3 == 5U && funct7 == 0U) {
            d.alu_op = static_cast<uint8_t>(CORE_ALU_SRL);
            d.imm = static_cast<uint64_t>((inst >> 20) & 0x1fU);
        } else if (funct3 == 5U && funct7 == 0x20U) {
            d.alu_op = static_cast<uint8_t>(CORE_ALU_SRA);
            d.imm = static_cast<uint64_t>((inst >> 20) & 0x1fU);
        } else d.legal = false;
    } else if (opcode == 0x33U || opcode == 0x3bU) {
        d.writes_rd = true;
        d.use_rs1 = true;
        d.use_rs2 = true;
        d.word_op = (opcode == 0x3bU);
        if (funct7 == 0x00U) {
            if (funct3 == 0U) d.alu_op = static_cast<uint8_t>(CORE_ALU_ADD);
            else if (funct3 == 1U) d.alu_op = static_cast<uint8_t>(CORE_ALU_SLL);
            else if (funct3 == 2U && !d.word_op) d.alu_op = static_cast<uint8_t>(CORE_ALU_SLT);
            else if (funct3 == 3U && !d.word_op) d.alu_op = static_cast<uint8_t>(CORE_ALU_SLTU);
            else if (funct3 == 4U && !d.word_op) d.alu_op = static_cast<uint8_t>(CORE_ALU_XOR);
            else if (funct3 == 5U) d.alu_op = static_cast<uint8_t>(CORE_ALU_SRL);
            else if (funct3 == 6U && !d.word_op) d.alu_op = static_cast<uint8_t>(CORE_ALU_OR);
            else if (funct3 == 7U && !d.word_op) d.alu_op = static_cast<uint8_t>(CORE_ALU_AND);
            else d.legal = false;
        } else if (funct7 == 0x20U) {
            if (funct3 == 0U) d.alu_op = static_cast<uint8_t>(CORE_ALU_SUB);
            else if (funct3 == 5U) d.alu_op = static_cast<uint8_t>(CORE_ALU_SRA);
            else d.legal = false;
        } else if (funct7 == 0x01U) {
            d.is_muldiv = true;
            if (funct3 == 0U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_MUL);
            else if (!d.word_op && funct3 == 1U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_MULH);
            else if (!d.word_op && funct3 == 2U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_MULHSU);
            else if (!d.word_op && funct3 == 3U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_MULHU);
            else if (funct3 == 4U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_DIV);
            else if (funct3 == 5U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_DIVU);
            else if (funct3 == 6U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_REM);
            else if (funct3 == 7U) d.muldiv_op = static_cast<uint8_t>(CORE_MDU_REMU);
            else d.legal = false;
        } else d.legal = false;
    } else if (opcode == 0x73U) {
        Int<12> csr = inst >> 20;
        bool valid_csr_op = funct3 == 1U || funct3 == 2U || funct3 == 3U ||
                            funct3 == 5U || funct3 == 6U || funct3 == 7U;
        d.is_fp_csr = true;
        d.writes_rd = true;
        d.use_rs1 = funct3 >= 1U && funct3 <= 3U;
        if (!valid_csr_op || (csr != 0x001U && csr != 0x002U && csr != 0x003U)) d.legal = false;
    } else if (opcode == 0x0fU && funct3 == 0U && d.rd == 0U && d.rs1 == 0U) {
        d.is_fence = true;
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

inline CoreIfIdStage core_ifid_invalid() {
    CoreIfIdStage s;
    s.valid = false;
    s.pc = 0;
    s.predicted_next_pc = 0;
    s.prediction_hit = false;
    s.inst = 0;
    return s;
}

inline CoreIdExStage core_idex_invalid() {
    CoreIdExStage s;
    s.valid = false;
    s.pc = 0;
    s.predicted_next_pc = 0;
    s.prediction_hit = false;
    s.rs1_value = 0;
    s.rs2_value = 0;
    s.frs1_value = 0;
    s.frs2_value = 0;
    s.frs3_value = 0;
    s.dec = core_decoded_default(0);
    s.dec.legal = false;
    return s;
}

inline CoreExMemStage core_exmem_invalid() {
    CoreExMemStage s;
    s.valid = false;
    s.pc = 0;
    s.inst = 0;
    s.writes_rd = false;
    s.writes_frd = false;
    s.rd = 0;
    s.result = 0;
    s.is_load = false;
    s.is_store = false;
    s.is_float_mem = false;
    s.mem_width = 8;
    s.mem_unsigned = false;
    s.mem_addr = 0;
    s.store_data = 0;
    s.fflags = 0;
    s.writes_fflags = false;
    s.new_fflags = 0;
    s.writes_frm = false;
    s.new_frm = 0;
    s.error = false;
    s.error_code = static_cast<uint8_t>(CORE_ERR_NONE);
    s.error_value = 0;
    return s;
}

inline CoreMemWbStage core_memwb_invalid() {
    CoreMemWbStage s;
    s.valid = false;
    s.pc = 0;
    s.inst = 0;
    s.writes_rd = false;
    s.writes_frd = false;
    s.rd = 0;
    s.wb_data = 0;
    s.fflags = 0;
    s.writes_fflags = false;
    s.new_fflags = 0;
    s.writes_frm = false;
    s.new_frm = 0;
    s.error = false;
    s.error_code = static_cast<uint8_t>(CORE_ERR_NONE);
    s.error_value = 0;
    return s;
}

inline bool core_naturally_aligned(uint64_t addr, uint8_t width) {
    return (addr & (static_cast<uint64_t>(width) - 1ULL)) == 0ULL;
}

inline uint64_t core_load_extend(uint64_t value, uint8_t width, bool is_unsigned) {
    if (width == 1U) {
        uint64_t v = value & 0xffULL;
        return is_unsigned ? v : core_sign_extend(v, 8);
    }
    if (width == 2U) {
        uint64_t v = value & 0xffffULL;
        return is_unsigned ? v : core_sign_extend(v, 16);
    }
    if (width == 4U) {
        uint64_t v = value & 0xffffffffULL;
        return is_unsigned ? v : core_sign_extend(v, 32);
    }
    return value;
}

inline uint64_t core_alu_execute(const CoreDecodedInst &d, uint64_t lhs, uint64_t rhs) {
    uint64_t result = 0;
    Int<6> shamt = rhs & (d.word_op ? 31ULL : 63ULL);
    if (d.alu_op == CORE_ALU_ADD) result = lhs + rhs;
    else if (d.alu_op == CORE_ALU_SUB) result = lhs - rhs;
    else if (d.alu_op == CORE_ALU_SLL) {
        result = d.word_op ? static_cast<uint64_t>(static_cast<uint32_t>(lhs) << shamt.to<uint32_t>())
                            : (lhs << shamt.to<uint32_t>());
    } else if (d.alu_op == CORE_ALU_SLT) {
        result = (static_cast<int64_t>(lhs) < static_cast<int64_t>(rhs)) ? 1ULL : 0ULL;
    } else if (d.alu_op == CORE_ALU_SLTU) result = (lhs < rhs) ? 1ULL : 0ULL;
    else if (d.alu_op == CORE_ALU_XOR) result = lhs ^ rhs;
    else if (d.alu_op == CORE_ALU_SRL) {
        result = d.word_op ? static_cast<uint64_t>(static_cast<uint32_t>(lhs) >> shamt.to<uint32_t>())
                            : (lhs >> shamt.to<uint32_t>());
    } else if (d.alu_op == CORE_ALU_SRA) {
        result = d.word_op ? static_cast<uint64_t>(static_cast<int32_t>(lhs) >> shamt.to<uint32_t>()) :
                             static_cast<uint64_t>(static_cast<int64_t>(lhs) >> shamt.to<uint32_t>());
    } else if (d.alu_op == CORE_ALU_OR) result = lhs | rhs;
    else if (d.alu_op == CORE_ALU_AND) result = lhs & rhs;
    return d.word_op ? core_sign_extend_32(result) : result;
}

inline CoreExMemStage core_execute(const CoreIdExStage &id, uint64_t lhs, uint64_t rhs_value) {
    const CoreDecodedInst &d = id.dec;
    CoreExMemStage e = core_exmem_invalid();
    e.valid = id.valid;
    e.pc = id.pc;
    e.inst = d.inst;
    e.writes_rd = d.writes_rd;
    e.writes_frd = d.writes_frd;
    e.rd = d.rd;
    e.is_load = d.is_load;
    e.is_store = d.is_store;
    e.is_float_mem = d.is_float_mem;
    e.mem_width = d.mem_width;
    e.mem_unsigned = d.mem_unsigned;
    e.mem_addr = lhs + d.imm;
    e.store_data = rhs_value;

    if (!d.legal) {
        e.writes_rd = false;
        e.writes_frd = false;
        e.error = true;
        e.error_code = static_cast<uint8_t>(CORE_ERR_ILLEGAL_INSTRUCTION);
        e.error_value = static_cast<uint64_t>(d.inst);
        return e;
    }

    if (d.is_lui) e.result = d.imm;
    else if (d.is_auipc) e.result = id.pc + d.imm;
    else if (d.is_jal || d.is_jalr) e.result = id.pc + 4ULL;
    else if (d.is_load || d.is_store) {
        if (!core_naturally_aligned(e.mem_addr, d.mem_width)) {
            e.writes_rd = false;
            e.writes_frd = false;
            e.error = true;
            e.error_code = static_cast<uint8_t>(d.is_load ? CORE_ERR_LOAD_MISALIGNED : CORE_ERR_STORE_MISALIGNED);
            e.error_value = e.mem_addr;
        }
    } else if (!d.is_branch && !d.is_fence) {
        uint64_t rhs = d.use_imm ? d.imm : rhs_value;
        e.result = core_alu_execute(d, lhs, rhs);
    }
    return e;
}

inline CoreMemWbStage core_to_memwb(const CoreExMemStage &e, uint64_t wb_data) {
    CoreMemWbStage w = core_memwb_invalid();
    w.valid = e.valid;
    w.pc = e.pc;
    w.inst = e.inst;
    w.writes_rd = e.writes_rd;
    w.writes_frd = e.writes_frd;
    w.rd = e.rd;
    w.wb_data = wb_data;
    w.fflags = e.fflags;
    w.writes_fflags = e.writes_fflags;
    w.new_fflags = e.new_fflags;
    w.writes_frm = e.writes_frm;
    w.new_frm = e.new_frm;
    w.error = e.error;
    w.error_code = e.error_code;
    w.error_value = e.error_value;
    return w;
}

inline uint64_t core_forward_operand(
    uint64_t original,
    bool used,
    uint8_t rs,
    const CoreExMemStage &ex,
    const CoreMemWbStage &wb) {
    if (!used || rs == 0U) return 0ULL;
    if (ex.valid && !ex.error && ex.writes_rd && !ex.is_load && ex.rd != 0U && ex.rd == rs) {
        return ex.result;
    }
    if (wb.valid && !wb.error && wb.writes_rd && wb.rd != 0U && wb.rd == rs) {
        return wb.wb_data;
    }
    return original;
}

inline uint64_t core_forward_foperand(
    uint64_t original,
    bool used,
    uint8_t rs,
    const CoreExMemStage &ex,
    const CoreMemWbStage &wb) {
    if (!used) return 0ULL;
    if (ex.valid && !ex.error && ex.writes_frd && !ex.is_load && ex.rd == rs) {
        return ex.result;
    }
    if (wb.valid && !wb.error && wb.writes_frd && wb.rd == rs) {
        return wb.wb_data;
    }
    return original;
}
}

REGISTER(cycle_count, uint64_t) {
    cycle_count = 0;
}

REGISTER(instret_count, uint64_t) {
    instret_count = 0;
}

REGISTER(fetch_pc, uint64_t) {
    fetch_pc = static_cast<uint64_t>(RESET_PC);
}

REGISTER(regfile, uint64_t, dims=[32], ports=1) {
    for (uint32_t i = 0; i < 32U; ++i) {
        regfile[i] = 0;
    }
}

REGISTER(fp_regfile, uint64_t, dims=[32], ports=1) {
    for (uint32_t i = 0; i < 32U; ++i) {
        fp_regfile[i] = 0;
    }
}

// Five exception flags; the rounding mode is 0..7.
REGISTER(fp_fflags, Int<5>) {
    fp_fflags = 0;
}

REGISTER(fp_frm, Int<3>) {
    fp_frm = static_cast<uint8_t>(FP_RM_RNE);
}

REGISTER(if_id, CoreIfIdStage) {
    if_id = core_ifid_invalid();
}

REGISTER(id_ex, CoreIdExStage) {
    id_ex = core_idex_invalid();
}

REGISTER(ex_mem, CoreExMemStage) {
    ex_mem = core_exmem_invalid();
}

REGISTER(mem_wb, CoreMemWbStage) {
    mem_wb = core_memwb_invalid();
}

CHILD_INSTANCE(BranchPredictor, branch_predictor,
    PARAM(ENABLE_DYNAMIC)=ENABLE_BRANCH_PREDICTOR);
CHILD_INSTANCE(MDU, mdu);
CHILD_INSTANCE(FPU, fpu);

USE_CHILD_SERVICE(branch_predictor, predict, predict_branch,
    ARG(uint64_t) pc, RESP(BranchPrediction) prediction);
USE_CHILD_SERVICE(branch_predictor, update, update_branch,
    ARG(BranchUpdate) update_info);
USE_CHILD_QUERY(branch_predictor, stats, predictor_stats, BranchPredictorStats);
USE_CHILD_SERVICE(mdu, s1input, mdu_input,
    ARG(uint8_t) op,
    ARG(bool) word_op,
    ARG(uint64_t) lhs,
    ARG(uint64_t) rhs);
USE_CHILD_SERVICE(mdu, sNoutput, mdu_output, RESP(uint64_t) result);
USE_CHILD_QUERY(mdu, status, mdu_status, CoreMduStatus);
USE_CHILD_SERVICE(fpu, s1input, fpu_input,
    ARG(uint32_t) inst,
    ARG(uint64_t) rs1,
    ARG(uint64_t) rs2,
    ARG(uint64_t) rs3,
    ARG(uint8_t) frm);
USE_CHILD_SERVICE(fpu, sNoutput, fpu_output,
    RESP(uint64_t) result,
    RESP(uint8_t) fflags);
USE_CHILD_QUERY(fpu, busy_status, fpu_busy_status, bool);

QUERY(status, CoreStatus) {
    CoreStatus s;
    s.cycle_count = cycle_count;
    s.instret_count = instret_count;
    s.next_fetch_pc = fetch_pc;
    s.if_id_valid = if_id.get().valid;
    s.id_ex_valid = id_ex.get().valid;
    s.ex_mem_valid = ex_mem.get().valid;
    s.mem_wb_valid = mem_wb.get().valid;
    CoreMduStatus mdu = mdu_status();
    s.muldiv_busy = mdu.busy;
    s.muldiv_remaining = mdu.remaining;
    s.fpu_busy = fpu_busy_status();
    s.fflags = fp_fflags.get().to<uint8_t>();
    s.frm = fp_frm.get().to<uint8_t>();
    s.error_pending = mem_wb.get().valid && mem_wb.get().error;
    s.error_code = mem_wb.get().error_code;
    s.error_pc = mem_wb.get().pc;
    s.error_inst = mem_wb.get().inst;
    s.error_value = mem_wb.get().error_value;
    return s;
}

QUERY(registers, CoreRegisterFile) {
    CoreRegisterFile out;
    for (uint32_t i = 0; i < 32U; ++i) {
        out[i] = (i == 0U) ? 0ULL : regfile[i];
    }
    return out;
}

QUERY(float_registers, CoreFloatRegisterFile) {
    CoreFloatRegisterFile out;
    for (uint32_t i = 0; i < 32U; ++i) {
        out[i] = fp_regfile[i];
    }
    return out;
}

QUERY(branch_stats, BranchPredictorStats) {
    return predictor_stats();
}

TICK_IMPL() {
    // ----------------------------------------------------------------------
    // Pipeline state as read this cycle.  The body is organised in two layers:
    //
    //   1. side-effect-free logic - predicates, forwarded operands, execute
    //      payloads and the per-stage selections - evaluated up front;
    //   2. the externally visible actions - the child-service transactions and
    //      the register writes - which stay behind their own predicates, and
    //      are the only statements left inside an if.
    //
    // A stage register therefore has one mutually exclusive writer per cycle (a
    // single setnext whose value is selected), never a "next value" copy that
    // is written back at the end of the tick.
    // ----------------------------------------------------------------------
    CoreIfIdStage if_stage = if_id.get();
    CoreIdExStage id_stage = id_ex.get();
    CoreExMemStage ex_stage = ex_mem.get();
    CoreMemWbStage wb_stage = mem_wb.get();
    CoreMduStatus mdu_state = mdu_status();
    bool fpu_busy = fpu_busy_status();
    // Pure decode of the instruction waiting in if/id; the ID section below and
    // the capture payload both consume it.
    CoreDecodedInst decoded = core_decode(if_stage.inst);

    // ----------------------------------------------------------------------
    // WB: retire the mem/wb instruction into the architectural state.
    //
    // Every predicate below is a pure function of the stage register contents,
    // so it is evaluated here, outside the write-back ifs.  The ifs themselves
    // only perform the selective register writes.
    // ----------------------------------------------------------------------
    bool wb_retire        = wb_stage.valid && !wb_stage.error;
    bool wb_writes_rd     = wb_retire && wb_stage.writes_rd && wb_stage.rd != 0U;
    bool wb_writes_frd    = wb_retire && wb_stage.writes_frd;
    bool wb_writes_fflags = wb_retire && wb_stage.writes_fflags;
    bool wb_accum_fflags  = wb_retire && !wb_stage.writes_fflags && wb_stage.fflags != 0U;
    bool wb_writes_frm    = wb_retire && wb_stage.writes_frm;

    if (wb_writes_rd) {
        regfile.setnext<0>(wb_stage.rd, wb_stage.wb_data);
    }
    if (wb_writes_frd) {
        fp_regfile.setnext<0>(wb_stage.rd, wb_stage.wb_data);
    }
    if (wb_writes_fflags) {
        fp_fflags.setnext(wb_stage.new_fflags);
    } else if (wb_accum_fflags) {
        fp_fflags.setnext(fp_fflags.get() | wb_stage.fflags);
    }
    if (wb_writes_frm) {
        fp_frm.setnext(wb_stage.new_frm);
    }
    // Counted only while the write-back slot actually retires: the predicate
    // belongs on the write-enable side, not in the counter's data path.
    if (wb_retire) {
        instret_count.setnext(instret_count + 1ULL);
    }

    // ----------------------------------------------------------------------
    // MEM: the ex/mem instruction drives the data port; it retires into mem/wb
    // once the access is accepted and otherwise holds ex/mem.
    //
    // The data port request is the only externally visible action of this
    // stage, so it is the only thing left under an if; the byte lane, masks and
    // the load extension are pure and are computed up front.
    // ----------------------------------------------------------------------
    bool mem_access = ex_stage.valid && !ex_stage.error &&
                      (ex_stage.is_load || ex_stage.is_store);
    uint64_t aligned_addr = ex_stage.mem_addr & ~7ULL;
    Int<6> byte_shift = (ex_stage.mem_addr & 7ULL) * 8ULL;
    uint8_t base_mask = (ex_stage.mem_width == 8U) ? 0xffU :
                        static_cast<uint8_t>((1U << ex_stage.mem_width) - 1U);
    uint8_t shifted_wmask =
        static_cast<uint8_t>(base_mask << (ex_stage.mem_addr & 7ULL));
    uint64_t shifted_wdata = ex_stage.store_data << byte_shift.to<uint32_t>();

    uint64_t raw_rdata = 0;
    bool mem_retires = false;
    if (mem_access) {
        mem_retires = dmem(
            aligned_addr,
            ex_stage.is_store,
            shifted_wdata,
            ex_stage.is_store ? shifted_wmask : static_cast<uint8_t>(0),
            raw_rdata);
    }
    bool memory_stall = mem_access && !mem_retires;

    uint64_t lane_data = raw_rdata >> byte_shift.to<uint32_t>();
    uint64_t load_data =
        ex_stage.is_float_mem
            ? ((ex_stage.mem_width == 4U) ? (0xffffffff00000000ULL | (lane_data & 0xffffffffULL))
                                          : lane_data)
            : core_load_extend(lane_data, ex_stage.mem_width, ex_stage.mem_unsigned);
    uint64_t wb_data = (mem_retires && ex_stage.is_load) ? load_data : ex_stage.result;
    bool mem_wb_valid = mem_retires ||
                        (ex_stage.valid && (ex_stage.error || (!ex_stage.is_load && !ex_stage.is_store)));
    // mem/wb: the access result, or an empty slot when MEM produced nothing.
    if (mem_wb_valid) {
        mem_wb.setnext(core_to_memwb(ex_stage, wb_data));
    } else {
        mem_wb.setnext(core_memwb_invalid());
    }

    // ----------------------------------------------------------------------
    // Operand forwarding.  The EX and ID blocks consume these values, and a
    // stalled id/ex slot keeps them for the producer that is leaving WB.
    // ----------------------------------------------------------------------
    uint64_t lhs = core_forward_operand(id_stage.rs1_value, id_stage.dec.use_rs1, id_stage.dec.rs1, ex_stage, wb_stage);
    uint64_t rhs = core_forward_operand(id_stage.rs2_value, id_stage.dec.use_rs2, id_stage.dec.rs2, ex_stage, wb_stage);
    uint64_t frs1 = core_forward_foperand(id_stage.frs1_value, id_stage.dec.use_frs1, id_stage.dec.rs1, ex_stage, wb_stage);
    uint64_t frs2 = core_forward_foperand(id_stage.frs2_value, id_stage.dec.use_frs2, id_stage.dec.rs2, ex_stage, wb_stage);
    uint64_t frs3 = core_forward_foperand(id_stage.frs3_value, id_stage.dec.use_frs3, id_stage.dec.frs3, ex_stage, wb_stage);

    // ----------------------------------------------------------------------
    // ID/EX issue predicates and payloads.  All of this is a pure function of
    // the stage registers and the forwarded operands, so it is evaluated
    // unconditionally; the ifs further down only fire the child-service
    // transactions and apply the resulting values.
    // ----------------------------------------------------------------------
    bool id_muldiv_legal = id_stage.dec.is_muldiv && id_stage.dec.legal;
    bool id_fpu_legal    = id_stage.dec.is_fpu && id_stage.dec.legal;
    bool id_issues       = !memory_stall && id_stage.valid;
    bool id_issue_muldiv = id_issues && id_muldiv_legal;
    bool id_issue_fpu    = id_issues && id_fpu_legal;
    bool id_issue_other  = id_issues && !id_muldiv_legal && !id_fpu_legal;

    // FP control state as seen by this instruction: the WB and MEM stages still
    // in flight are forwarded ahead of the architectural copies.
    uint8_t forwarded_fflags = fp_fflags.get().to<uint8_t>();
    uint8_t forwarded_frm = fp_frm.get().to<uint8_t>();
    if (wb_stage.valid && !wb_stage.error) {
        if (wb_stage.writes_fflags) forwarded_fflags = wb_stage.new_fflags;
        else forwarded_fflags = static_cast<uint8_t>(forwarded_fflags | wb_stage.fflags);
        if (wb_stage.writes_frm) forwarded_frm = wb_stage.new_frm;
    }
    if (ex_stage.valid && !ex_stage.error) {
        if (ex_stage.writes_fflags) forwarded_fflags = ex_stage.new_fflags;
        else forwarded_fflags = static_cast<uint8_t>(forwarded_fflags | ex_stage.fflags);
        if (ex_stage.writes_frm) forwarded_frm = ex_stage.new_frm;
    }

    // Execute payloads.  The mul/div and FP completion paths retire the decoded
    // instruction with its rs2 operand; the remaining paths use the
    // frs2-or-rs2 operand selected below.
    uint64_t execute_rhs = id_stage.dec.use_frs2 ? frs2 : rhs;
    CoreExMemStage ex_complete = core_execute(id_stage, lhs, rhs);
    CoreExMemStage ex_alu = core_execute(id_stage, lhs, execute_rhs);

    // Illegal dynamic rounding mode: an FP instruction that cannot start.
    bool dynamic_rm = ((id_stage.dec.inst >> 12) & 7U) == FP_RM_DYN;
    bool fpu_rm_illegal = id_issue_fpu && !fpu_busy && dynamic_rm && forwarded_frm > FP_RM_RMM;
    CoreExMemStage ex_rm_illegal = ex_complete;
    ex_rm_illegal.writes_rd = false;
    ex_rm_illegal.writes_frd = false;
    ex_rm_illegal.error = true;
    ex_rm_illegal.error_code = static_cast<uint8_t>(CORE_ERR_ILLEGAL_INSTRUCTION);
    ex_rm_illegal.error_value = static_cast<uint64_t>(id_stage.dec.inst);

    // FP CSR read/modify/write, resolved into the ALU payload up front.
    const CoreDecodedInst &d = id_stage.dec;
    uint32_t csr = d.inst >> 20;
    uint32_t csr_funct3 = (d.inst >> 12) & 7U;
    uint64_t csr_old = (csr == 0x001U) ? static_cast<uint64_t>(forwarded_fflags) :
                       ((csr == 0x002U) ? static_cast<uint64_t>(forwarded_frm) :
                        ((static_cast<uint64_t>(forwarded_frm) << 5) | forwarded_fflags));
    uint64_t csr_source = (csr_funct3 >= 5U) ? static_cast<uint64_t>(d.rs1) : lhs;
    bool csr_always_write = csr_funct3 == 1U || csr_funct3 == 5U;
    bool csr_set_bits = csr_funct3 == 2U || csr_funct3 == 6U;
    bool csr_clear_bits = csr_funct3 == 3U || csr_funct3 == 7U;
    bool csr_write = csr_always_write || csr_source != 0ULL;
    uint64_t csr_new = csr_set_bits ? (csr_old | csr_source) :
                       (csr_clear_bits ? (csr_old & ~csr_source) : csr_source);
    if (d.legal && d.is_fp_csr) {
        ex_alu.result = csr_old;
        if (csr_write && (csr == 0x001U || csr == 0x003U)) {
            ex_alu.writes_fflags = true;
            ex_alu.new_fflags = static_cast<uint8_t>(csr_new & 0x1fULL);
        }
        if (csr_write && (csr == 0x002U || csr == 0x003U)) {
            ex_alu.writes_frm = true;
            ex_alu.new_frm = static_cast<uint8_t>((csr == 0x003U ? (csr_new >> 5) : csr_new) & 7ULL);
        }
    }

    // Control transfer resolution.
    bool control_inst = d.legal && (d.is_jal || d.is_jalr || d.is_branch);
    bool control_taken = d.is_jal || d.is_jalr;
    if (d.is_branch) {
        control_taken = (d.branch_op == CORE_BR_EQ) ? (lhs == rhs) :
                        (d.branch_op == CORE_BR_NE) ? (lhs != rhs) :
                        (d.branch_op == CORE_BR_LT) ? (static_cast<int64_t>(lhs) < static_cast<int64_t>(rhs)) :
                        (d.branch_op == CORE_BR_GE) ? (static_cast<int64_t>(lhs) >= static_cast<int64_t>(rhs)) :
                        (d.branch_op == CORE_BR_LTU) ? (lhs < rhs) :
                        (d.branch_op == CORE_BR_GEU) ? (lhs >= rhs) : false;
    }
    uint64_t control_target = d.is_jalr ? ((lhs + d.imm) & ~1ULL) : (id_stage.pc + d.imm);
    bool control_misaligned = control_inst && control_taken && (control_target & 3ULL) != 0ULL;
    uint64_t actual_next_pc = control_taken ? control_target : (id_stage.pc + 4ULL);
    bool control_update = id_issue_other && control_inst && !control_misaligned;
    if (control_misaligned) {
        ex_alu.error = true;
        ex_alu.writes_rd = false;
        ex_alu.error_code = static_cast<uint8_t>(CORE_ERR_INSTRUCTION_MISALIGNED);
        ex_alu.error_value = control_target;
    }
    bool branch_redirect = control_update && (actual_next_pc != id_stage.predicted_next_pc);
    uint64_t branch_target = branch_redirect ? actual_next_pc : fetch_pc;
    BranchUpdate update_info;
    update_info.pc = id_stage.pc;
    update_info.target = control_target;
    update_info.actual_next_pc = actual_next_pc;
    update_info.predicted_next_pc = id_stage.predicted_next_pc;
    update_info.predicted_hit = id_stage.prediction_hit;
    update_info.conditional = d.is_branch;
    update_info.taken = control_taken;

    // ----------------------------------------------------------------------
    // Child-service transactions.  These are the only externally visible
    // actions of the issue stage, so they stay behind their own predicates.
    // ----------------------------------------------------------------------
    uint64_t mdu_result = 0;
    bool mdu_completes = false;
    if (id_issue_muldiv && mdu_state.busy) {
        mdu_completes = mdu_output(mdu_result);
    }
    if (id_issue_muldiv && !mdu_state.busy) {
        mdu_input(d.muldiv_op, d.word_op, lhs, rhs);
    }

    uint64_t fpu_result = 0;
    uint8_t fpu_result_fflags = 0;
    bool fpu_completes = false;
    if (id_issue_fpu && fpu_busy) {
        fpu_completes = fpu_output(fpu_result, fpu_result_fflags);
    }
    if (id_issue_fpu && !fpu_busy && !fpu_rm_illegal) {
        fpu_input(d.inst, d.use_frs1 ? frs1 : lhs, frs2, frs3, forwarded_frm);
    }
    if (control_update) {
        update_branch(update_info);
    }

    // ----------------------------------------------------------------------
    // Issue outcome: one precomputed payload is selected for ex/mem.
    // ----------------------------------------------------------------------
    bool issue_ex = mdu_completes || fpu_completes || fpu_rm_illegal || id_issue_other;
    bool id_consumed = issue_ex;
    CoreExMemStage issued_ex = core_exmem_invalid();
    if (mdu_completes || fpu_completes) {
        issued_ex = ex_complete;
        issued_ex.result = mdu_completes ? mdu_result : fpu_result;
        if (fpu_completes) {
            issued_ex.fflags = fpu_result_fflags;
        }
    } else if (fpu_rm_illegal) {
        issued_ex = ex_rm_illegal;
    } else if (id_issue_other) {
        issued_ex = ex_alu;
    }

    // ----------------------------------------------------------------------
    // ex/mem: MEM holds it while its access is pending, EX refills it when an
    // instruction issues, and the slot is empty otherwise.  All three cases
    // write, so each branch carries its own enable-side predicate.
    // ----------------------------------------------------------------------
    if (memory_stall) {
        ex_mem.setnext(ex_stage);
    } else if (issue_ex) {
        ex_mem.setnext(issued_ex);
    } else {
        ex_mem.setnext(core_exmem_invalid());
    }

    // ----------------------------------------------------------------------
    // ID: move the decoded if/id instruction into id/ex when that slot is free;
    // the front end below then refills if/id.  The operand capture and the
    // stall/redirect/fire selects are all pure, so they are computed here and
    // the slot write below is a single value selection.
    // ----------------------------------------------------------------------
    bool integer_load_use = id_stage.valid && id_stage.dec.legal && id_stage.dec.is_load &&
                            id_stage.dec.writes_rd && id_stage.dec.rd != 0U &&
                            ((decoded.use_rs1 && decoded.rs1 == id_stage.dec.rd) ||
                             (decoded.use_rs2 && decoded.rs2 == id_stage.dec.rd));
    bool float_load_use = id_stage.valid && id_stage.dec.legal && id_stage.dec.is_load &&
                          id_stage.dec.writes_frd &&
                          ((decoded.use_frs1 && decoded.rs1 == id_stage.dec.rd) ||
                           (decoded.use_frs2 && decoded.rs2 == id_stage.dec.rd) ||
                           (decoded.use_frs3 && decoded.frs3 == id_stage.dec.rd));
    bool load_use_hazard = integer_load_use || float_load_use;
    bool id_slot_free = !(id_stage.valid && !id_consumed);
    bool id_captures = !memory_stall && !branch_redirect && id_slot_free &&
                       if_stage.valid && !load_use_hazard;
    bool issue_fetch = !memory_stall && !branch_redirect && (id_captures || !if_stage.valid);

    // Held id/ex slot for a stalled memory access: the same instruction with
    // this cycle's forwarded operands.
    CoreIdExStage held_id = id_stage;
    held_id.rs1_value = lhs;
    held_id.rs2_value = rhs;
    held_id.frs1_value = frs1;
    held_id.frs2_value = frs2;
    held_id.frs3_value = frs3;

    // Capture payload: the register reads with the WB bypass applied.
    CoreIdExStage captured = core_idex_invalid();
    captured.valid = true;
    captured.pc = if_stage.pc;
    captured.predicted_next_pc = if_stage.predicted_next_pc;
    captured.prediction_hit = if_stage.prediction_hit;
    captured.rs1_value = (decoded.rs1 == 0U) ? 0ULL : regfile[decoded.rs1];
    captured.rs2_value = (decoded.rs2 == 0U) ? 0ULL : regfile[decoded.rs2];
    captured.frs1_value = fp_regfile[decoded.rs1];
    captured.frs2_value = fp_regfile[decoded.rs2];
    captured.frs3_value = fp_regfile[decoded.frs3];
    if (wb_stage.valid && !wb_stage.error && wb_stage.writes_rd && wb_stage.rd != 0U) {
        if (decoded.use_rs1 && decoded.rs1 == wb_stage.rd) captured.rs1_value = wb_stage.wb_data;
        if (decoded.use_rs2 && decoded.rs2 == wb_stage.rd) captured.rs2_value = wb_stage.wb_data;
    }
    if (wb_stage.valid && !wb_stage.error && wb_stage.writes_frd) {
        if (decoded.use_frs1 && decoded.rs1 == wb_stage.rd) captured.frs1_value = wb_stage.wb_data;
        if (decoded.use_frs2 && decoded.rs2 == wb_stage.rd) captured.frs2_value = wb_stage.wb_data;
        if (decoded.use_frs3 && decoded.frs3 == wb_stage.rd) captured.frs3_value = wb_stage.wb_data;
    }
    captured.dec = decoded;

    // id/ex: the stalled slot with its forwarded operands, a redirected-away
    // slot, the instruction decoded above, or the slot EX just consumed.  The
    // final "keep the slot" case is a real hold, so it is left as no write at
    // all and its predicate stays out of the data path.
    if (memory_stall) {
        id_ex.setnext(held_id);
    } else if (branch_redirect) {
        id_ex.setnext(core_idex_invalid());
    } else if (id_captures) {
        id_ex.setnext(captured);
    } else if (id_consumed) {
        id_ex.setnext(core_idex_invalid());
    }

    // ----------------------------------------------------------------------
    // IF: fetch the next instruction whenever the pipeline advances.  The
    // prediction is a pure combinational read, so it is evaluated every cycle;
    // the instruction fetch is a request to the outside and stays guarded.
    // ----------------------------------------------------------------------
    BranchPrediction prediction;
    predict_branch(fetch_pc, prediction);
    uint32_t fetched_inst = 0;
    if (issue_fetch) {
        ifetch(fetch_pc, fetched_inst);
    }
    CoreIfIdStage fetched = core_ifid_invalid();
    fetched.valid = issue_fetch;
    fetched.pc = fetch_pc;
    fetched.predicted_next_pc = prediction.next_pc;
    fetched.prediction_hit = prediction.hit;
    fetched.inst = fetched_inst;
    uint64_t predicted_next_pc = issue_fetch ? prediction.next_pc : fetch_pc;

    // if/id: a redirect empties the slot, otherwise the fetch above fills it
    // with the next instruction.  "Hold" is simply no write, which keeps the
    // stall/redirect predicate on the enable side.
    if (branch_redirect) {
        if_id.setnext(core_ifid_invalid());
    } else if (issue_fetch) {
        if_id.setnext(fetched);
    }
    // fetch pc: the redirect target, or the predicted target; holding the PC is
    // again no write at all.
    if (branch_redirect) {
        fetch_pc.setnext(branch_target);
    } else if (issue_fetch) {
        fetch_pc.setnext(predicted_next_pc);
    }

    // Free running cycle counter of the status query.
    cycle_count.setnext(cycle_count + 1ULL);
}
