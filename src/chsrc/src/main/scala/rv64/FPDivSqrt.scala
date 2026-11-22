package rv64

import chisel3._
import chisel3.util._

/** Finite non-zero significand divider/square-rooter used by [[FPU]].
  * One quotient/root bit is generated per clock for 64 clocks.  IEEE special
  * cases and final rounding intentionally belong to FPU, as in the SV design.
  */
class FPDivSqrtIO extends Bundle {
  val req_valid = Input(Bool()); val req_ready = Output(Bool())
  val req_sqrt = Input(Bool()); val req_sign = Input(Bool())
  val req_significand_a = Input(UInt(64.W)); val req_significand_b = Input(UInt(64.W))
  val req_scale = Input(SInt(32.W))
  val resp_valid = Output(Bool()); val resp_ready = Input(Bool())
  val resp_sign = Output(Bool()); val resp_magnitude = Output(UInt(256.W)); val resp_scale = Output(SInt(32.W))
  val busy = Output(Bool())
}

class FPDivSqrt extends Module {
  val io = IO(new FPDivSqrtIO)
  val busy = RegInit(false.B); val sqrt = RegInit(false.B); val sign = RegInit(false.B)
  val scale = RegInit(0.S(32.W)); val iteration = RegInit(0.U(7.W))
  val divDivisor = RegInit(0.U(65.W)); val divRemainder = RegInit(0.U(65.W)); val divQuotient = RegInit(0.U(128.W))
  val sqrtRadicand = RegInit(0.U(128.W)); val sqrtRemainder = RegInit(0.U(130.W)); val sqrtRoot = RegInit(0.U(64.W))

  val divTrial = divRemainder << 1
  val divGE = divTrial >= divDivisor
  val divRemainderNext = Mux(divGE, divTrial - divDivisor, divTrial)
  val divQuotientNext = Cat(divQuotient(126, 0), divGE)
  val sqrtRadicandNext = sqrtRadicand << 2
  val sqrtTrialRemainder = Cat(sqrtRemainder(127, 0), sqrtRadicand(127, 126))
  val sqrtTrial = Cat(0.U(66.W), sqrtRoot, 0.U(2.W)) | 1.U(130.W)
  val sqrtGE = sqrtTrialRemainder >= sqrtTrial
  val sqrtRemainderNext = Mux(sqrtGE, sqrtTrialRemainder - sqrtTrial, sqrtTrialRemainder)
  val sqrtRootNext = Cat(sqrtRoot(62, 0), sqrtGE)

  io.req_ready := !busy
  io.busy := busy
  io.resp_valid := busy && iteration === 64.U
  io.resp_sign := sign
  io.resp_scale := scale
  io.resp_magnitude := Mux(sqrt,
    Cat(0.U(192.W), sqrtRoot(63, 1), (sqrtRemainder.orR || sqrtRoot(0)).asUInt),
    Cat(0.U(128.W), divQuotient(127, 1), (divRemainder.orR || divQuotient(0)).asUInt))

  when(io.resp_valid && io.resp_ready) {
    busy := false.B
  }.elsewhen(busy && iteration < 64.U) {
    iteration := iteration + 1.U
    when(sqrt) {
      sqrtRadicand := sqrtRadicandNext
      sqrtRemainder := sqrtRemainderNext
      sqrtRoot := sqrtRootNext
    }.otherwise {
      divRemainder := divRemainderNext
      divQuotient := divQuotientNext
    }
  }.elsewhen(io.req_valid && io.req_ready) {
    busy := true.B; sqrt := io.req_sqrt; sign := io.req_sign; iteration := 0.U
    when(io.req_sqrt) {
      // Keep the low 128 bits of (significand << 64/65), exactly like the
      // fixed-width SV assignment (the leading zeros make truncation explicit).
      sqrtRadicand := Mux(io.req_scale(0),
        Cat(0.U(63.W), io.req_significand_a, 0.U(65.W))(127,0),
        Cat(0.U(64.W), io.req_significand_a, 0.U(64.W))(127,0))
      sqrtRemainder := 0.U; sqrtRoot := 0.U
      val adjusted = Mux(io.req_scale(0), io.req_scale - 1.S, io.req_scale)
      scale := (adjusted >> 1).asSInt - 32.S
    }.otherwise {
      divDivisor := Cat(0.U(1.W), io.req_significand_b)
      val ge = Cat(0.U(1.W), io.req_significand_a) >= Cat(0.U(1.W), io.req_significand_b)
      divRemainder := Mux(ge, Cat(0.U(1.W), io.req_significand_a) - Cat(0.U(1.W), io.req_significand_b),
        Cat(0.U(1.W), io.req_significand_a))
      divQuotient := ge.asUInt
      scale := io.req_scale - 64.S
    }
  }
}
