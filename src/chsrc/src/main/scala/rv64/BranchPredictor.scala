package rv64

import chisel3._
import chisel3.util._
import _root_.circt.stage.ChiselStage

/** 64-entry direct-mapped BTB and two-bit conditional direction predictor.
  *
  * This is the always-enabled counterpart of svsrc/core/BranchPredictor.sv.
  * Lookups are combinational from the pre-clock state; training changes state
  * only at the following clock edge.
  */
class BranchPredictorIO extends Bundle {
  val predict_pc = Input(UInt(64.W))
  val predicted_next_pc = Output(UInt(64.W))
  val predicted_hit = Output(Bool())
  val predicted_taken = Output(Bool())
  val update_valid = Input(Bool())
  val update_pc = Input(UInt(64.W))
  val update_target = Input(UInt(64.W))
  val update_actual_next_pc = Input(UInt(64.W))
  val update_predicted_next_pc = Input(UInt(64.W))
  val update_predicted_hit = Input(Bool())
  val update_conditional = Input(Bool())
  val update_taken = Input(Bool())
  val prediction_count = Output(UInt(64.W))
  val misprediction_count = Output(UInt(64.W))
  val btb_hit_count = Output(UInt(64.W))
}

class BranchPredictor extends Module {
  val io = IO(new BranchPredictorIO)
  val valid = RegInit(VecInit(Seq.fill(64)(false.B)))
  val tag = RegInit(VecInit(Seq.fill(64)(0.U(56.W))))
  val target = RegInit(VecInit(Seq.fill(64)(0.U(64.W))))
  val conditional = RegInit(VecInit(Seq.fill(64)(false.B)))
  // Weakly not-taken after reset or allocation, as in the SV implementation.
  val counter = RegInit(VecInit(Seq.fill(64)(1.U(2.W))))
  val predictions = RegInit(0.U(64.W))
  val mispredictions = RegInit(0.U(64.W))
  val hits = RegInit(0.U(64.W))

  val pi = io.predict_pc(7, 2)
  val ui = io.update_pc(7, 2)
  val hit = valid(pi) && tag(pi) === io.predict_pc(63, 8)
  val taken = hit && (!conditional(pi) || counter(pi) >= 2.U)
  val updateMatches = valid(ui) && tag(ui) === io.update_pc(63, 8)
  io.predicted_hit := hit
  io.predicted_taken := taken
  io.predicted_next_pc := Mux(taken, target(pi), io.predict_pc + 4.U)
  io.prediction_count := predictions
  io.misprediction_count := mispredictions
  io.btb_hit_count := hits

  when(io.update_valid) {
    predictions := predictions + 1.U
    when(io.update_actual_next_pc =/= io.update_predicted_next_pc) { mispredictions := mispredictions + 1.U }
    when(io.update_predicted_hit) { hits := hits + 1.U }
    valid(ui) := true.B
    tag(ui) := io.update_pc(63, 8)
    conditional(ui) := io.update_conditional
    when(!updateMatches || !io.update_conditional || io.update_taken) { target(ui) := io.update_target }
    when(updateMatches && conditional(ui) && io.update_conditional) {
      when(io.update_taken && counter(ui) =/= 3.U) { counter(ui) := counter(ui) + 1.U }
        .elsewhen(!io.update_taken && counter(ui) =/= 0.U) { counter(ui) := counter(ui) - 1.U }
    }.otherwise { counter(ui) := 1.U }
  }
}

object GenerateBranchPredictor extends App {
  ChiselStage.emitSystemVerilogFile(new BranchPredictor, args = args,
    firtoolOpts = Array("-disable-all-randomization", "-strip-debug-info"))
}
