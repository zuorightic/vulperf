"""Cycle-accurate, synthesizable PyMTL counterpart of svsrc/core/Core.sv.

The module keeps the reference port list (plus PyMTL's implicit ``clk`` and
``reset``, of which only ``clk`` is used), the same five pipeline stages, the
same combinational fixed point (WB -> MEM -> EX -> ID -> IF) and the same
child modules: BranchPredictor, MDU and FPU. ``comb()`` is the ``always_comb``
block of the reference, ``registers()`` is its ``always_ff`` block.
"""
from pymtl3 import *

from pysrc.core.BranchPredictor import BranchPredictor
from pysrc.core.FPU import FPU
from pysrc.core.MDU import MDU

from .common import Decoded, ForwardValue, Execute, IdEx, IfId, InstructionDecode, Result


class Core(Component):
    """RV64IMFD five-stage pipeline, port- and cycle-compatible with Core.sv."""

    def construct(s, reset_pc=0):
        # ------------------------------------------------------------ ports
        s.rstn = InPort()
        s.ifetch_valid = OutPort()
        s.ifetch_addr = OutPort(Bits64)
        s.ifetch_inst = InPort(Bits32)
        s.dmem_valid = OutPort()
        s.dmem_write = OutPort()
        s.dmem_addr = OutPort(Bits64)
        s.dmem_wdata = OutPort(Bits64)
        s.dmem_wmask = OutPort(Bits8)
        s.dmem_ready = InPort()
        s.dmem_rdata = InPort(Bits64)
        s.cycle_count = OutPort(Bits64)
        s.instret_count = OutPort(Bits64)
        s.next_fetch_pc = OutPort(Bits64)
        s.registers = [OutPort(Bits64) for _ in range(32)]
        s.float_registers = [OutPort(Bits64) for _ in range(32)]
        s.fflags = OutPort(Bits5)
        s.frm = OutPort(Bits3)
        s.pipeline_valid = OutPort(Bits4)
        s.muldiv_busy = OutPort()
        s.fpu_busy = OutPort()
        s.muldiv_remaining = OutPort(Bits6)
        s.error_pending = OutPort()
        s.error_code = OutPort(Bits3)
        s.error_pc = OutPort(Bits64)
        s.error_value = OutPort(Bits64)
        s.error_inst = OutPort(Bits32)
        s.prediction_count = OutPort(Bits64)
        s.misprediction_count = OutPort(Bits64)
        s.btb_hit_count = OutPort(Bits64)

        # ------------------------------------------- pipeline stage registers
        s.if_id = Wire(IfId)
        s.id_ex = Wire(IdEx)
        s.ex_mem = Wire(Result)
        s.mem_wb = Wire(Result)
        s.fetch_pc = Wire(Bits64)
        s.next_if = Wire(IfId)
        s.next_id = Wire(IdEx)
        s.next_ex = Wire(Result)
        s.next_wb = Wire(Result)
        s.next_pc = Wire(Bits64)

        # ------------------------------------------------ combinational nets
        s.decoded = Wire(Decoded)
        s.lhs = Wire(Bits64)
        s.rhs = Wire(Bits64)
        s.frs1 = Wire(Bits64)
        s.frs2 = Wire(Bits64)
        s.frs3 = Wire(Bits64)
        s.ex = Wire(Result)
        s.forwarded_fflags = Wire(Bits5)
        s.forwarded_frm = Wire(Bits3)
        s.base_mask = Wire(Bits8)
        s.lane_data = Wire(Bits64)
        s.memory_stall = Wire()
        s.load_hazard = Wire()
        s.redirect = Wire()
        s.branch_update = Wire()
        s.branch_taken = Wire()
        s.branch_target = Wire(Bits64)
        s.actual_pc = Wire(Bits64)
        s.mdu_path = Wire()
        s.fpu_path = Wire()
        s.exec_b = Wire(Bits64)
        s.fpu_rs1 = Wire(Bits64)
        s.fpu_frm = Wire(Bits8)

        # ------------------------------------------------- child interconnect
        s.predicted_pc = Wire(Bits64)
        s.predicted_hit = Wire()
        s.predicted_taken = Wire()
        s.bp_predictions = Wire(Bits64)
        s.bp_mispredictions = Wire(Bits64)
        s.bp_hits = Wire(Bits64)
        s.mdu_in = Wire()
        s.mdu_in_ready = Wire()
        s.mdu_out = Wire()
        s.mdu_out_ready = Wire()
        s.mdu_result = Wire(Bits64)
        s.mdu_busy = Wire()
        s.mdu_remaining = Wire(Bits6)
        s.fpu_in = Wire()
        s.fpu_in_ready = Wire()
        s.fpu_out = Wire()
        s.fpu_out_ready = Wire()
        s.fpu_result = Wire(Bits64)
        s.fpu_flags = Wire(Bits5)
        s.fpu_busy_wire = Wire()

        # --------------------------------------------------------- children
        s.branch_predictor = BranchPredictor()
        s.branch_predictor.rstn //= s.rstn
        s.branch_predictor.predict_pc //= s.fetch_pc
        s.branch_predictor.predicted_next_pc //= s.predicted_pc
        s.branch_predictor.predicted_hit //= s.predicted_hit
        s.branch_predictor.predicted_taken //= s.predicted_taken
        s.branch_predictor.update_valid //= s.branch_update
        s.branch_predictor.update_pc //= s.id_ex.pc
        s.branch_predictor.update_target //= s.branch_target
        s.branch_predictor.update_actual_next_pc //= s.actual_pc
        s.branch_predictor.update_predicted_next_pc //= s.id_ex.predicted_next_pc
        s.branch_predictor.update_predicted_hit //= s.id_ex.prediction_hit
        s.branch_predictor.update_conditional //= s.id_ex.dec.is_branch
        s.branch_predictor.update_taken //= s.branch_taken
        s.branch_predictor.prediction_count //= s.bp_predictions
        s.branch_predictor.misprediction_count //= s.bp_mispredictions
        s.branch_predictor.btb_hit_count //= s.bp_hits

        s.mdu = MDU()
        s.mdu.rstn //= s.rstn
        s.mdu.s1_valid //= s.mdu_in
        s.mdu.s1_ready //= s.mdu_in_ready
        s.mdu.s1_op //= s.id_ex.dec.muldiv_op
        s.mdu.s1_word //= s.id_ex.dec.word_op
        s.mdu.s1_lhs //= s.lhs
        s.mdu.s1_rhs //= s.rhs
        s.mdu.sn_valid //= s.mdu_out
        s.mdu.sn_ready //= s.mdu_out_ready
        s.mdu.sn_result //= s.mdu_result
        s.mdu.busy //= s.mdu_busy
        s.mdu.remaining //= s.mdu_remaining

        s.fpu = FPU()
        s.fpu.rstn //= s.rstn
        s.fpu.s1_valid //= s.fpu_in
        s.fpu.s1_ready //= s.fpu_in_ready
        s.fpu.s1_inst //= s.id_ex.dec.inst
        s.fpu.s1_rs1 //= s.fpu_rs1
        s.fpu.s1_rs2 //= s.frs2
        s.fpu.s1_rs3 //= s.frs3
        s.fpu.s1_frm //= s.fpu_frm
        s.fpu.sn_valid //= s.fpu_out
        s.fpu.sn_ready //= s.fpu_out_ready
        s.fpu.sn_result //= s.fpu_result
        s.fpu.sn_fflags //= s.fpu_flags
        s.fpu.busy //= s.fpu_busy_wire

        # --------------------------------------- datapath helper components
        s.decode_unit = InstructionDecode()
        s.decode_unit.ins //= s.if_id.inst
        s.decoded //= s.decode_unit.out

        s.execute_unit = Execute()
        s.execute_unit.id //= s.id_ex
        s.execute_unit.a //= s.lhs
        s.execute_unit.b //= s.exec_b
        s.ex //= s.execute_unit.out

        s.fwd_rs1 = ForwardValue()
        s.fwd_rs1.original //= s.id_ex.rs1_value
        s.fwd_rs1.used //= s.id_ex.dec.use_rs1
        s.fwd_rs1.rs //= s.id_ex.dec.rs1
        s.fwd_rs1.ex //= s.ex_mem
        s.fwd_rs1.wb //= s.mem_wb
        s.lhs //= s.fwd_rs1.out

        s.fwd_rs2 = ForwardValue()
        s.fwd_rs2.original //= s.id_ex.rs2_value
        s.fwd_rs2.used //= s.id_ex.dec.use_rs2
        s.fwd_rs2.rs //= s.id_ex.dec.rs2
        s.fwd_rs2.ex //= s.ex_mem
        s.fwd_rs2.wb //= s.mem_wb
        s.rhs //= s.fwd_rs2.out

        s.fwd_frs1 = ForwardValue(floating=True)
        s.fwd_frs1.original //= s.id_ex.frs1_value
        s.fwd_frs1.used //= s.id_ex.dec.use_frs1
        s.fwd_frs1.rs //= s.id_ex.dec.rs1
        s.fwd_frs1.ex //= s.ex_mem
        s.fwd_frs1.wb //= s.mem_wb
        s.frs1 //= s.fwd_frs1.out

        s.fwd_frs2 = ForwardValue(floating=True)
        s.fwd_frs2.original //= s.id_ex.frs2_value
        s.fwd_frs2.used //= s.id_ex.dec.use_frs2
        s.fwd_frs2.rs //= s.id_ex.dec.rs2
        s.fwd_frs2.ex //= s.ex_mem
        s.fwd_frs2.wb //= s.mem_wb
        s.frs2 //= s.fwd_frs2.out

        s.fwd_frs3 = ForwardValue(floating=True)
        s.fwd_frs3.original //= s.id_ex.frs3_value
        s.fwd_frs3.used //= s.id_ex.dec.use_frs3
        s.fwd_frs3.rs //= s.id_ex.dec.frs3
        s.fwd_frs3.ex //= s.ex_mem
        s.fwd_frs3.wb //= s.mem_wb
        s.frs3 //= s.fwd_frs3.out

        # ------------------------------------------------------------ comb
        @update
        def issue_paths():
            s.mdu_path @= (s.id_ex.dec.is_muldiv & s.id_ex.dec.legal)
            s.fpu_path @= (s.id_ex.dec.is_fpu & s.id_ex.dec.legal)
            s.exec_b @= s.rhs if (s.mdu_path | s.fpu_path) \
                else (s.frs2 if s.id_ex.dec.use_frs2 else s.rhs)
            s.fpu_rs1 @= s.frs1 if s.id_ex.dec.use_frs1 else s.lhs
            s.fpu_frm @= zext(s.forwarded_frm, 8)

        @update
        def comb():
            # Next-state flow follows WB -> MEM -> EX -> ID -> IF, exactly as
            # the reference always_comb block.
            s.next_pc @= s.fetch_pc
            s.next_if @= s.if_id
            s.next_id @= s.id_ex
            s.next_ex @= Result()
            s.next_wb @= Result()
            s.forwarded_fflags @= s.fflags
            s.forwarded_frm @= s.frm
            if s.mem_wb.valid & ~s.mem_wb.error:
                s.forwarded_fflags @= s.mem_wb.new_fflags if s.mem_wb.writes_fflags \
                    else (s.forwarded_fflags | s.mem_wb.fflags)
                if s.mem_wb.writes_frm:
                    s.forwarded_frm @= s.mem_wb.new_frm
            if s.ex_mem.valid & ~s.ex_mem.error:
                s.forwarded_fflags @= s.ex_mem.new_fflags if s.ex_mem.writes_fflags \
                    else (s.forwarded_fflags | s.ex_mem.fflags)
                if s.ex_mem.writes_frm:
                    s.forwarded_frm @= s.ex_mem.new_frm

            dmem_valid = s.ex_mem.valid & ~s.ex_mem.error & \
                (s.ex_mem.is_load | s.ex_mem.is_store)
            s.dmem_valid @= dmem_valid
            s.dmem_addr @= concat(s.ex_mem.mem_addr[3:64], Bits3(0))
            s.dmem_write @= s.ex_mem.is_store
            # Byte lane position in bits, as in the reference's {addr[2:0],3'b0}.
            lane_bits = concat(s.ex_mem.mem_addr[0:3], Bits3(0))
            s.dmem_wdata @= s.ex_mem.store_data << zext(lane_bits, 64)
            s.base_mask @= Bits8(0xff) if s.ex_mem.mem_width == 8 else \
                (Bits8(1) << zext(s.ex_mem.mem_width, 8)) - Bits8(1)
            s.dmem_wmask @= (s.base_mask << zext(s.ex_mem.mem_addr[0:3], 8)) \
                if s.ex_mem.is_store else Bits8(0)
            s.lane_data @= s.dmem_rdata >> zext(lane_bits, 64)
            s.memory_stall @= dmem_valid & ~s.dmem_ready
            if s.ex_mem.valid:
                if s.memory_stall:
                    s.next_ex @= s.ex_mem
                else:
                    s.next_wb @= s.ex_mem
                    if dmem_valid & s.ex_mem.is_load:
                        if s.ex_mem.is_float_mem:
                            s.next_wb.result @= concat(Bits32(0xffffffff), s.lane_data[0:32]) \
                                if s.ex_mem.mem_width == 4 else s.lane_data
                        elif s.ex_mem.mem_width == 1:
                            s.next_wb.result @= sext(s.lane_data[0:8], 64) \
                                if (~s.ex_mem.mem_unsigned & s.lane_data[7]) \
                                else zext(s.lane_data[0:8], 64)
                        elif s.ex_mem.mem_width == 2:
                            s.next_wb.result @= sext(s.lane_data[0:16], 64) \
                                if (~s.ex_mem.mem_unsigned & s.lane_data[15]) \
                                else zext(s.lane_data[0:16], 64)
                        elif s.ex_mem.mem_width == 4:
                            s.next_wb.result @= sext(s.lane_data[0:32], 64) \
                                if (~s.ex_mem.mem_unsigned & s.lane_data[31]) \
                                else zext(s.lane_data[0:32], 64)
                        else:
                            s.next_wb.result @= s.lane_data

            s.redirect @= 0
            s.branch_update @= 0
            s.branch_taken @= 0
            s.branch_target @= s.fetch_pc
            s.actual_pc @= s.fetch_pc
            s.mdu_in @= 0
            s.mdu_out @= 0
            s.fpu_in @= 0
            s.fpu_out @= 0
            csr_old = Bits64(0)
            csr_source = Bits64(0)
            csr_new = Bits64(0)
            csr_write = Bits1(0)

            if ~s.memory_stall & s.id_ex.valid:
                if s.mdu_path:
                    s.mdu_out @= s.mdu_busy
                    s.mdu_in @= ~s.mdu_busy
                    if s.mdu_busy & s.mdu_out_ready:
                        s.next_ex @= s.ex
                        s.next_ex.result @= s.mdu_result
                        s.next_id @= IdEx()
                elif s.fpu_path:
                    s.fpu_out @= s.fpu_busy_wire
                    if s.fpu_busy_wire & s.fpu_out_ready:
                        s.next_ex @= s.ex
                        s.next_ex.result @= s.fpu_result
                        s.next_ex.fflags @= s.fpu_flags
                        s.next_id @= IdEx()
                    elif ~s.fpu_busy_wire:
                        if (s.id_ex.dec.inst[12:15] == 7) & (s.forwarded_frm > 4):
                            s.next_ex @= s.ex
                            s.next_ex.error @= 1
                            s.next_ex.error_code @= 1
                            s.next_ex.error_value @= zext(s.id_ex.dec.inst, 64)
                            s.next_ex.writes_rd @= 0
                            s.next_ex.writes_frd @= 0
                            s.next_id @= IdEx()
                        else:
                            s.fpu_in @= 1
                else:
                    s.next_ex @= s.ex
                    s.next_id @= IdEx()
                    if s.id_ex.dec.legal & s.id_ex.dec.is_fp_csr:
                        if s.id_ex.dec.inst[20:32] == 1:
                            csr_old = zext(s.forwarded_fflags, 64)
                        elif s.id_ex.dec.inst[20:32] == 2:
                            csr_old = zext(s.forwarded_frm, 64)
                        else:
                            csr_old = zext(concat(s.forwarded_frm, s.forwarded_fflags), 64)
                        csr_source = zext(s.id_ex.dec.rs1, 64) if s.id_ex.dec.inst[14] else s.lhs
                        csr_write = (s.id_ex.dec.inst[12:14] == 1) | (csr_source != 0)
                        if s.id_ex.dec.inst[12:14] == 2:
                            csr_new = csr_old | csr_source
                        elif s.id_ex.dec.inst[12:14] == 3:
                            csr_new = csr_old & ~csr_source
                        else:
                            csr_new = csr_source
                        s.next_ex.result @= csr_old
                        if csr_write & (s.id_ex.dec.inst[20:32] != 2):
                            s.next_ex.writes_fflags @= 1
                            s.next_ex.new_fflags @= csr_new[0:5]
                        if csr_write & (s.id_ex.dec.inst[20:32] != 1):
                            s.next_ex.writes_frm @= 1
                            s.next_ex.new_frm @= csr_new[5:8] \
                                if s.id_ex.dec.inst[20:32] == 3 else csr_new[0:3]
                    if s.id_ex.dec.legal & \
                            (s.id_ex.dec.is_jal | s.id_ex.dec.is_jalr | s.id_ex.dec.is_branch):
                        s.branch_taken @= s.id_ex.dec.is_jal | s.id_ex.dec.is_jalr
                        if s.id_ex.dec.is_branch:
                            if s.id_ex.dec.branch_op == 0:
                                s.branch_taken @= s.lhs == s.rhs
                            elif s.id_ex.dec.branch_op == 1:
                                s.branch_taken @= s.lhs != s.rhs
                            elif s.id_ex.dec.branch_op == 4:
                                s.branch_taken @= s.lhs[63] \
                                    if (s.lhs[63] ^ s.rhs[63]) \
                                    else (s.lhs[0:63] < s.rhs[0:63])
                            elif s.id_ex.dec.branch_op == 5:
                                s.branch_taken @= ~(s.lhs[63] \
                                    if (s.lhs[63] ^ s.rhs[63]) \
                                    else (s.lhs[0:63] < s.rhs[0:63]))
                            elif s.id_ex.dec.branch_op == 6:
                                s.branch_taken @= s.lhs < s.rhs
                            elif s.id_ex.dec.branch_op == 7:
                                s.branch_taken @= s.lhs >= s.rhs
                        s.branch_target @= ((s.lhs + s.id_ex.dec.imm) &
                                            Bits64(0xfffffffffffffffe)) \
                            if s.id_ex.dec.is_jalr else (s.id_ex.pc + s.id_ex.dec.imm)
                        if s.branch_taken & (s.branch_target[0:2] != 0):
                            s.next_ex.error @= 1
                            s.next_ex.writes_rd @= 0
                            s.next_ex.error_code @= 2
                            s.next_ex.error_value @= s.branch_target
                        else:
                            s.actual_pc @= s.branch_target if s.branch_taken \
                                else (s.id_ex.pc + Bits64(4))
                            s.branch_update @= 1
                            s.redirect @= s.actual_pc != s.id_ex.predicted_next_pc

            s.load_hazard @= (s.id_ex.valid & s.id_ex.dec.legal & s.id_ex.dec.is_load) & \
                (((s.id_ex.dec.writes_rd & (s.id_ex.dec.rd != 0)) &
                  (((s.decoded.use_rs1) & (s.decoded.rs1 == s.id_ex.dec.rd)) |
                   ((s.decoded.use_rs2) & (s.decoded.rs2 == s.id_ex.dec.rd)))) |
                 (s.id_ex.dec.writes_frd &
                  (((s.decoded.use_frs1) & (s.decoded.rs1 == s.id_ex.dec.rd)) |
                   ((s.decoded.use_frs2) & (s.decoded.rs2 == s.id_ex.dec.rd)) |
                   ((s.decoded.use_frs3) & (s.decoded.frs3 == s.id_ex.dec.rd)))))

            if s.memory_stall:
                s.next_if @= s.if_id
                s.next_id @= s.id_ex
                s.next_pc @= s.fetch_pc
                # WB still retires while MEM is blocked; keep its bypass values
                # before the producer leaves the pipeline.
                s.next_id.rs1_value @= s.lhs
                s.next_id.rs2_value @= s.rhs
                s.next_id.frs1_value @= s.frs1
                s.next_id.frs2_value @= s.frs2
                s.next_id.frs3_value @= s.frs3
            elif s.redirect:
                s.next_if @= IfId()
                s.next_id @= IdEx()
                s.next_pc @= s.actual_pc
            elif ~s.next_id.valid & s.if_id.valid & ~s.load_hazard:
                s.next_id @= IdEx()
                s.next_id.valid @= 1
                s.next_id.pc @= s.if_id.pc
                s.next_id.predicted_next_pc @= s.if_id.predicted_next_pc
                s.next_id.prediction_hit @= s.if_id.prediction_hit
                s.next_id.dec @= s.decoded
                s.next_id.rs1_value @= Bits64(0) if s.decoded.rs1 == 0 \
                    else s.registers[s.decoded.rs1]
                s.next_id.rs2_value @= Bits64(0) if s.decoded.rs2 == 0 \
                    else s.registers[s.decoded.rs2]
                s.next_id.frs1_value @= s.float_registers[s.decoded.rs1]
                s.next_id.frs2_value @= s.float_registers[s.decoded.rs2]
                s.next_id.frs3_value @= s.float_registers[s.decoded.frs3]
                if s.mem_wb.valid & ~s.mem_wb.error:
                    if s.mem_wb.writes_rd & (s.mem_wb.rd != 0):
                        if s.decoded.use_rs1 & (s.decoded.rs1 == s.mem_wb.rd):
                            s.next_id.rs1_value @= s.mem_wb.result
                        if s.decoded.use_rs2 & (s.decoded.rs2 == s.mem_wb.rd):
                            s.next_id.rs2_value @= s.mem_wb.result
                    if s.mem_wb.writes_frd:
                        if s.decoded.use_frs1 & (s.decoded.rs1 == s.mem_wb.rd):
                            s.next_id.frs1_value @= s.mem_wb.result
                        if s.decoded.use_frs2 & (s.decoded.rs2 == s.mem_wb.rd):
                            s.next_id.frs2_value @= s.mem_wb.result
                        if s.decoded.use_frs3 & (s.decoded.frs3 == s.mem_wb.rd):
                            s.next_id.frs3_value @= s.mem_wb.result
                s.next_if @= IfId()

            ifetch_valid = ~s.memory_stall & ~s.redirect & ~s.next_if.valid
            s.ifetch_valid @= ifetch_valid
            s.ifetch_addr @= s.fetch_pc
            if ifetch_valid:
                s.next_if.valid @= 1
                s.next_if.pc @= s.fetch_pc
                s.next_if.predicted_next_pc @= s.predicted_pc
                s.next_if.prediction_hit @= s.predicted_hit
                s.next_if.inst @= s.ifetch_inst
                s.next_pc @= s.predicted_pc

            # ------------------------------------------------ output drives
            s.next_fetch_pc @= s.fetch_pc
            s.pipeline_valid @= concat(s.mem_wb.valid, s.ex_mem.valid,
                                       s.id_ex.valid, s.if_id.valid)
            s.error_pending @= s.mem_wb.valid & s.mem_wb.error
            s.error_code @= s.mem_wb.error_code
            s.error_pc @= s.mem_wb.pc
            s.error_value @= s.mem_wb.error_value
            s.error_inst @= s.mem_wb.inst
            s.muldiv_busy @= s.mdu_busy
            s.muldiv_remaining @= s.mdu_remaining
            s.fpu_busy @= s.fpu_busy_wire
            s.prediction_count @= s.bp_predictions
            s.misprediction_count @= s.bp_mispredictions
            s.btb_hit_count @= s.bp_hits

        # ----------------------------------------------------------- seq
        @update_ff
        def seq_registers():
            if ~s.rstn:
                s.cycle_count <<= 0
                s.instret_count <<= 0
                s.fetch_pc <<= Bits64(reset_pc)
                s.if_id <<= IfId()
                s.id_ex <<= IdEx()
                s.ex_mem <<= Result()
                s.mem_wb <<= Result()
                s.fflags <<= 0
                s.frm <<= 0
                for i in range(32):
                    s.registers[i] <<= 0
                    s.float_registers[i] <<= 0
            else:
                s.cycle_count <<= s.cycle_count + Bits64(1)
                s.fetch_pc <<= s.next_pc
                s.if_id <<= s.next_if
                s.id_ex <<= s.next_id
                s.ex_mem <<= s.next_ex
                s.mem_wb <<= s.next_wb
                if s.mem_wb.valid & ~s.mem_wb.error:
                    s.instret_count <<= s.instret_count + Bits64(1)
                    if s.mem_wb.writes_rd & (s.mem_wb.rd != 0):
                        s.registers[s.mem_wb.rd] <<= s.mem_wb.result
                    if s.mem_wb.writes_frd:
                        s.float_registers[s.mem_wb.rd] <<= s.mem_wb.result
                    s.fflags <<= s.mem_wb.new_fflags if s.mem_wb.writes_fflags \
                        else (s.fflags | s.mem_wb.fflags)
                    if s.mem_wb.writes_frm:
                        s.frm <<= s.mem_wb.new_frm
