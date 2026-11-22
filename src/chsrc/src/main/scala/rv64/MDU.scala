package rv64

import chisel3._
import chisel3.util._
import _root_.circt.stage.ChiselStage

/** Blocking RV64M multiply/divide unit.
  *
  * This is a cycle-for-cycle implementation of svsrcnew/MDU.sv:
  *   - MUL family: sixteen 16x16 partial products, each walked through
  *     MUL_TERM/MUL_SHIFT/MUL_ACC before the result is selected.
  *   - DIV/REM family: one restoring quotient bit per DIV_RUN cycle.
  *
  * No Scala/Chisel division or remainder operator is used in the datapath.
  */
class MDUIO extends Bundle {
  val s1_valid = Input(Bool())
  val s1_ready = Output(Bool())
  val s1_op = Input(UInt(4.W))
  val s1_word = Input(Bool())
  val s1_lhs = Input(UInt(64.W))
  val s1_rhs = Input(UInt(64.W))
  val sn_valid = Input(Bool())
  val sn_ready = Output(Bool())
  val sn_result = Output(UInt(64.W))
  val busy = Output(Bool())
  val remaining = Output(UInt(6.W))
}

class MDU extends Module {
  val io = IO(new MDUIO)

  object Op {
    val MUL = 1.U(4.W); val MULH = 2.U(4.W); val MULHSU = 3.U(4.W); val MULHU = 4.U(4.W)
    val DIV = 5.U(4.W); val DIVU = 6.U(4.W); val REM = 7.U(4.W); val REMU = 8.U(4.W)
  }
  class DivState extends Bundle {
    val dividend = UInt(64.W)
    val divisor = UInt(65.W)
    val remainder = UInt(65.W)
    val quotient = UInt(64.W)
  }

  // State encoding matches the reference state_t enumeration.
  private val states = Enum(10)
  val stateIdle = states(0)
  val statePrep = states(1)
  val stateMulTerm = states(2)
  val stateMulShift = states(3)
  val stateMulAcc = states(4)
  val stateMulFinish = states(5)
  val stateDivRun = states(6)
  val stateDivFinish = states(7)
  val stateResult = states(8)
  val stateResponse = states(9)

  val state = RegInit(stateIdle)

  def divBit(s: DivState): DivState = {
    val result = Wire(new DivState)
    val trial = Cat(s.remainder(63, 0), s.dividend(63))
    val ge = trial >= s.divisor
    result.dividend := s.dividend << 1
    result.divisor := s.divisor
    result.remainder := Mux(ge, trial - s.divisor, trial)
    result.quotient := Cat(s.quotient(62, 0), ge)
    result
  }

  val word = RegInit(false.B)
  val multiply = RegInit(false.B)
  val negative = RegInit(false.B)
  val dividendNegative = RegInit(false.B)
  val divideByZero = RegInit(false.B)
  val op = RegInit(0.U(4.W))
  val groups = RegInit(0.U(6.W))

  val lhsQ = RegInit(0.U(64.W)); val rhsQ = RegInit(0.U(64.W))
  val original = RegInit(0.U(64.W))
  val lhsMag = RegInit(0.U(64.W)); val rhsMag = RegInit(0.U(64.W))
  val mulAIndex = RegInit(0.U(2.W)); val mulBIndex = RegInit(0.U(2.W))
  val product = RegInit(0.U(128.W))
  val mulTermQ = RegInit(0.U(32.W))
  val mulPartialQ = RegInit(0.U(128.W))
  val divWork = RegInit(0.U.asTypeOf(new DivState))
  val selected = RegInit(0.U(64.W))
  val snResultReg = RegInit(0.U(64.W))

  // Input-side operand preparation, sampled when IDLE accepts a request.
  val inputMultiply = io.s1_op >= Op.MUL && io.s1_op <= Op.MULHU
  val lhsSigned = Mux(inputMultiply,
    !io.s1_word && (io.s1_op === Op.MULH || io.s1_op === Op.MULHSU),
    io.s1_op === Op.DIV || io.s1_op === Op.REM)
  val rhsSigned = Mux(inputMultiply,
    !io.s1_word && io.s1_op === Op.MULH,
    io.s1_op === Op.DIV || io.s1_op === Op.REM)
  val mask = Mux(io.s1_word, "h00000000ffffffff".U(64.W), Fill(64, 1.U(1.W)))
  val lhsBits = io.s1_lhs & mask
  val rhsBits = io.s1_rhs & mask
  val lhsNegative = lhsSigned && Mux(io.s1_word, lhsBits(31), lhsBits(63))
  val rhsNegative = rhsSigned && Mux(io.s1_word, rhsBits(31), rhsBits(63))

  // Registered-copy operand preparation for PREP.
  val prepMask = Mux(word, "h00000000ffffffff".U(64.W), Fill(64, 1.U(1.W)))
  val prepLhsBits = lhsQ & prepMask
  val prepRhsBits = rhsQ & prepMask
  val prepLhsSigned = Mux(multiply,
    !word && (op === Op.MULH || op === Op.MULHSU),
    op === Op.DIV || op === Op.REM)
  val prepRhsSigned = Mux(multiply, !word && op === Op.MULH,
    op === Op.DIV || op === Op.REM)
  val prepLhsNeg = prepLhsSigned && Mux(word, prepLhsBits(31), prepLhsBits(63))
  val prepRhsNeg = prepRhsSigned && Mux(word, prepRhsBits(31), prepRhsBits(63))
  val prepLhsMag = Mux(prepLhsNeg, (0.U(64.W) - prepLhsBits) & prepMask, prepLhsBits)
  val prepRhsMag = Mux(prepRhsNeg, (0.U(64.W) - prepRhsBits) & prepMask, prepRhsBits)

  val divNext = divBit(divWork)

  def chunk(value: UInt, index: UInt): UInt =
    MuxLookup(index, value(63, 48))(Seq(
      0.U -> value(15, 0), 1.U -> value(31, 16), 2.U -> value(47, 32)))

  val mulTerm = chunk(lhsMag, mulAIndex) * chunk(rhsMag, mulBIndex)
  val mulShiftWords = mulAIndex +& mulBIndex
  val mulPartial = MuxLookup(mulShiftWords(2, 0), mulTermQ)(Seq(
    1.U -> (mulTermQ << 16), 2.U -> (mulTermQ << 32), 3.U -> (mulTermQ << 48),
    4.U -> (mulTermQ << 64), 5.U -> (mulTermQ << 80), 6.U -> (mulTermQ << 96)))
  val selectedSext = Mux(word, Cat(Fill(32, selected(31)), selected(31, 0)), selected)

  io.busy := state =/= stateIdle
  io.s1_ready := state === stateIdle
  io.sn_ready := state === stateResponse
  io.sn_result := snResultReg

  // Debug/status countdown: exact cycles until the stored response, saturating
  // at 63 because the counter is six bits wide.
  val triple = (mulAIndex << 2).&("h3f".U(6.W)) + mulBIndex
  val triple3 = Cat(0.U(1.W), triple) + (Cat(0.U(1.W), triple) << 1)
  val mulCount = MuxLookup(state, 1.U(7.W))(Seq(
    statePrep -> 52.U(7.W),
    stateMulTerm -> (51.U(7.W) - triple3),
    stateMulShift -> (50.U(7.W) - triple3),
    stateMulAcc -> (49.U(7.W) - triple3),
    stateMulFinish -> 3.U(7.W),
    stateResult -> 2.U(7.W),
    stateResponse -> 1.U(7.W)))
  val divCount = MuxLookup(state, 1.U(7.W))(Seq(
    statePrep -> 67.U(7.W),
    stateDivRun -> (4.U(7.W) + (63.U(7.W) - Cat(0.U(1.W), groups))),
    stateDivFinish -> 3.U(7.W),
    stateResult -> 2.U(7.W),
    stateResponse -> 1.U(7.W)))
  val count = Mux(state === stateIdle, 0.U(7.W), Mux(multiply, mulCount, divCount))
  io.remaining := Mux(count > 63.U, 63.U(6.W), count(5, 0))

  switch(state) {
    is(stateIdle) {
      when(io.s1_valid) {
        lhsQ := io.s1_lhs
        rhsQ := io.s1_rhs
        op := io.s1_op
        word := io.s1_word
        multiply := inputMultiply
        state := statePrep
      }
    }
    is(statePrep) {
      lhsMag := prepLhsMag
      rhsMag := prepRhsMag
      negative := prepLhsNeg ^ prepRhsNeg
      original := prepLhsBits
      when(multiply) {
        product := 0.U
        mulAIndex := 0.U
        mulBIndex := 0.U
        state := stateMulTerm
      }.otherwise {
        dividendNegative := prepLhsNeg
        divideByZero := prepRhsBits === 0.U
        divWork.dividend := prepLhsMag
        divWork.divisor := Cat(0.U(1.W), prepRhsMag)
        divWork.remainder := 0.U
        divWork.quotient := 0.U
        groups := 0.U
        state := stateDivRun
      }
    }
    is(stateMulTerm) {
      mulTermQ := mulTerm
      state := stateMulShift
    }
    is(stateMulShift) {
      mulPartialQ := mulPartial
      state := stateMulAcc
    }
    is(stateMulAcc) {
      product := product + mulPartialQ
      when(mulAIndex === 3.U && mulBIndex === 3.U) { state := stateMulFinish }
        .otherwise { state := stateMulTerm }
      when(mulBIndex =/= 3.U) {
        mulBIndex := mulBIndex + 1.U
      }.elsewhen(!(mulAIndex === 3.U && mulBIndex === 3.U)) {
        mulBIndex := 0.U
        mulAIndex := mulAIndex + 1.U
      }
    }
    is(stateMulFinish) {
      when(op === Op.MUL || word) {
        selected := Mux(negative, 0.U(64.W) - product(63, 0), product(63, 0))
      }.otherwise {
        val low = product(63, 0)
        val high = product(127, 64)
        selected := Mux(negative, 0.U(64.W) - high - Mux(low =/= 0.U, 1.U(64.W), 0.U(64.W)), high)
      }
      state := stateResult
    }
    is(stateDivRun) {
      divWork := divNext
      // The reference comparison reads the pre-increment groups value.
      when(groups === 63.U) { state := stateDivFinish }
      groups := groups + 1.U
    }
    is(stateDivFinish) {
      when(op === Op.REM || op === Op.REMU) {
        selected := Mux(dividendNegative, 0.U(64.W) - divWork.remainder(63, 0),
          divWork.remainder(63, 0))
      }.otherwise {
        selected := Mux(negative, 0.U(64.W) - divWork.quotient, divWork.quotient)
      }
      when(divideByZero) {
        selected := Mux(op === Op.REM || op === Op.REMU, original, Fill(64, 1.U(1.W)))
      }
      state := stateResult
    }
    is(stateResult) {
      snResultReg := selectedSext
      state := stateResponse
    }
    is(stateResponse) {
      when(io.sn_valid) { state := stateIdle }
    }
  }
}

object GenerateMDU extends App {
  ChiselStage.emitSystemVerilogFile(
    new MDU,
    args = args,
    firtoolOpts = Array("-disable-all-randomization", "-strip-debug-info")
  )
}
