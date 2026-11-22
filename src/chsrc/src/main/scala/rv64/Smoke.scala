package rv64

import chisel3._
import circt.stage.ChiselStage

class SmokeIO extends Bundle {
  val enable = Input(Bool())
  val a = Input(UInt(64.W))
  val b = Input(UInt(64.W))
  val valid = Output(Bool())
  val sum = Output(UInt(64.W))
  val accepted = Output(UInt(32.W))
}

/** Environment probe only; not a processor or a replacement for the RV64 ALU.
  * One registered addition, hold-on-disable, synchronous active-high reset.
  */
class Smoke extends Module {
  val io = IO(new SmokeIO)
  val sum = RegInit(0.U(64.W))
  val accepted = RegInit(0.U(32.W))
  val valid = RegNext(io.enable, false.B)
  when(io.enable) {
    sum := io.a + io.b
    accepted := accepted + 1.U
  }
  io.sum := sum
  io.accepted := accepted
  io.valid := valid
}

object Generate extends App {
  ChiselStage.emitSystemVerilogFile(
    new Smoke,
    args = args,
    firtoolOpts = Array("-disable-all-randomization", "-strip-debug-info")
  )
}
