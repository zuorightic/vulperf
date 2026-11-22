package rv64

import chisel3._
import chisel3.util._
import _root_.circt.stage.ChiselStage

/** Standalone arithmetic pipeline of the RV64FD unit: FADD/FSUB, FMUL and the
  * fused FMADD/FMSUB/FNMSUB/FNMADD family.
  *
  * Handwritten, synthesizable mirror of svsrcnew/FPUArithmetic.sv.  Interface
  * and latch style follow FPDivSqrt: one in-flight request (req_valid/
  * req_ready) and a stored response (resp_valid/resp_ready) that is presented
  * in the cycle its producing state is entered and held until it is consumed.
  * Operand unpacking and the shared normalization, rounding and encoding
  * stages stay in the FPU.
  */
class FPUArithmeticIO extends Bundle {
  val req_valid = Input(Bool()); val req_ready = Output(Bool())
  val req_class = Input(UInt(2.W))  // 0=add, 1=subtract, 2=multiply, 3=fused
  val req_neg_product = Input(Bool()); val req_neg_c = Input(Bool())
  val req_d = Input(Bool()); val req_rm = Input(UInt(3.W))
  val req_a = Input(new FPOperand); val req_b = Input(new FPOperand); val req_c = Input(new FPOperand)
  val resp_valid = Output(Bool()); val resp_ready = Input(Bool())
  val resp_result = Output(new FPUIntermediate)
}

class FPUArithmetic extends Module {
  val io = IO(new FPUArithmeticIO)

  // State encoding matches the pipeline states of the monolithic FPU.
  private val states = Enum(31)
  val stateIdle = states(0)
  val stateAddPrep = states(1)
  val stateAddScale = states(2)
  val stateAddAlign = states(3)
  val stateAddShift = states(4)
  val stateAddCmp = states(5)
  val stateAddSum0 = states(6)
  val stateAddSum1 = states(7)
  val stateAddSum2 = states(8)
  val stateAddSum3 = states(9)
  val stateAddSum4 = states(10)
  val stateAddSum5 = states(11)
  val stateMulProduct = states(12)
  val stateMulTerm = states(13)
  val stateMulShift = states(14)
  val stateMulAccLo = states(15)
  val stateMulAccHi = states(16)
  val stateMulDone = states(17)
  val stateFmaProduct = states(18)
  val stateFmaSpecial = states(19)
  val stateFmaScale0 = states(20)
  val stateFmaScale1 = states(21)
  val stateFmaAlignP = states(22)
  val stateFmaAlignC = states(23)
  val stateFmaCmp = states(24)
  val stateFmaSum0 = states(25)
  val stateFmaSum1 = states(26)
  val stateFmaSum2 = states(27)
  val stateFmaSum3 = states(28)
  val stateFmaSum4 = states(29)
  val stateFmaSum5 = states(30)


  def canonicalNaN(d: Bool) = Mux(d, "h7ff8000000000000".U(64.W), "hffffffff7fc00000".U(64.W))
  def infinity(sign: Bool, d: Bool) = Mux(d, Cat(sign, "h7ff".U(11.W), 0.U(52.W)),
    Cat("hffffffff".U(32.W), sign, "hff".U(8.W), 0.U(23.W)))
  def signedZero(sign: Bool, d: Bool) = Mux(d, Cat(sign, 0.U(63.W)),
    Cat("hffffffff".U(32.W), sign, 0.U(31.W)))

  // Width-clipped right shift with sticky bit jammed into bit 0.
  def rightJam(x: UInt, amount: UInt): UInt = {
    val amt = Mux(amount > 256.U, 256.U, amount)(8, 0)
    val shifted = Mux(amt === 256.U, 0.U(256.W), x >> amt)
    val sticky = Mux(amt === 0.U, false.B,
      Mux(amt === 256.U, x.orR, (Reverse(x) >> (256.U - amt)).orR))
    Cat(shifted(255, 1), shifted(0) || sticky)
  }

  def sigChunk(value: UInt, index: UInt): UInt =
    MuxLookup(index(1, 0), Cat(0.U(11.W), value(52, 48)))(Seq(
      0.U -> value(15, 0), 1.U -> value(31, 16), 2.U -> value(47, 32)))

  val a = RegInit(0.U.asTypeOf(new FPOperand))
  val b = RegInit(0.U.asTypeOf(new FPOperand))
  val c = RegInit(0.U.asTypeOf(new FPOperand))
  val state = RegInit(stateIdle)
  val classQ = RegInit(0.U(2.W))
  val d = RegInit(false.B)
  val rm = RegInit(0.U(3.W))
  val negProduct = RegInit(false.B)
  val negC = RegInit(false.B)
  val subtract = RegInit(false.B)

  // ---------------------------------------------------------------- add/sub
  val addBSign = b.sign ^ subtract
  val addBRaw = b.raw ^ Mux(subtract,
    Mux(d, "h8000000000000000".U(64.W), "h0000000080000000".U(64.W)), 0.U(64.W))
  val addScaleA = a.exponent - Mux(d, 52.S, 23.S)
  val addScaleB = b.exponent - Mux(d, 52.S, 23.S)
  val addCommonScale = Mux(addScaleA >= addScaleB, addScaleA, addScaleB)
  val addRoundScale = addCommonScale - 128.S

  // Special-class checks (mirrors add_calc's priority).
  val addSpecialHit = WireDefault(false.B)
  val addSpecialValue = WireDefault(canonicalNaN(d))
  val addSpecialFlags = WireDefault(0.U(5.W))
  when(a.nan || b.nan) {
    addSpecialHit := true.B
    addSpecialValue := canonicalNaN(d)
    addSpecialFlags := Mux(a.snan || b.snan, "b10000".U(5.W), 0.U(5.W))
  }.elsewhen(a.inf && b.inf && a.sign =/= addBSign) {
    addSpecialHit := true.B
    addSpecialValue := canonicalNaN(d)
    addSpecialFlags := "b10000".U(5.W)
  }.elsewhen(a.inf) {
    addSpecialHit := true.B
    addSpecialValue := infinity(a.sign, d)
  }.elsewhen(b.inf) {
    addSpecialHit := true.B
    addSpecialValue := infinity(addBSign, d)
  }.elsewhen(a.zero && b.zero) {
    addSpecialHit := true.B
    addSpecialValue := signedZero(Mux(a.sign === addBSign, a.sign, rm === 2.U), d)
  }.elsewhen(a.zero) {
    addSpecialHit := true.B
    addSpecialValue := Mux(d, addBRaw, Cat("hffffffff".U(32.W), addBRaw(31, 0)))
  }.elsewhen(b.zero) {
    addSpecialHit := true.B
    addSpecialValue := Mux(d, a.raw, Cat("hffffffff".U(32.W), a.raw(31, 0)))
  }

  val addScaleAQ = RegInit(0.S(32.W)); val addScaleBQ = RegInit(0.S(32.W))
  val addCommonScaleQ = RegInit(0.S(32.W))
  val addAlignAmtA = RegInit(0.S(32.W)); val addAlignAmtB = RegInit(0.S(32.W))
  val addShiftAmtA = Mux(addAlignAmtA >= 0.S, addAlignAmtA.asUInt, 0.U(32.W))
  val addShiftAmtB = Mux(addAlignAmtB >= 0.S, addAlignAmtB.asUInt, 0.U(32.W))
  val addMagA = rightJam(Cat(0.U(75.W), a.sig, 0.U(128.W)), addShiftAmtA)
  val addMagB = rightJam(Cat(0.U(75.W), b.sig, 0.U(128.W)), addShiftAmtB)
  val addMagAQ = RegInit(0.U(256.W)); val addMagBQ = RegInit(0.U(256.W))

  // Compare/op-select from the aligned operands.
  val addSumSel = WireDefault(0.U(2.W))
  when(a.sign =/= addBSign) {
    when(addMagAQ >= addMagBQ) { addSumSel := 1.U }.otherwise { addSumSel := 2.U }
  }

  val addSumSelQ = RegInit(0.U(2.W))
  val addSum = RegInit(0.U(256.W))
  val addSumCarryQ = RegInit(false.B)
  // Low 128-bit segment add/subtract with carry/borrow in bit 128.
  val loA = addMagAQ(127, 0); val loB = addMagBQ(127, 0)
  val addSumLo = Mux(addSumSelQ === 0.U, Cat(0.U(1.W), loA) +& Cat(0.U(1.W), loB),
    Mux(addSumSelQ === 1.U, Cat(0.U(1.W), loA) +& Cat(0.U(1.W), ~loB) +& 1.U(129.W),
      Cat(0.U(1.W), loB) +& Cat(0.U(1.W), ~loA) +& 1.U(129.W)))

  // Upper segments of the same add/subtract, one shallow group per state.
  val p64a = addMagAQ(191, 128); val q64a = addMagBQ(191, 128)
  val carryInA = Cat(0.U(64.W), addSumCarryQ)
  val addSeg64 = Mux(addSumSelQ === 0.U, Cat(0.U(1.W), p64a) +& Cat(0.U(1.W), q64a) +& carryInA,
    Mux(addSumSelQ === 1.U, Cat(0.U(1.W), p64a) +& Cat(0.U(1.W), ~q64a) +& carryInA,
      Cat(0.U(1.W), q64a) +& Cat(0.U(1.W), ~p64a) +& carryInA))
  val p32a = addMagAQ(223, 192); val q32a = addMagBQ(223, 192)
  val carry64a = Cat(0.U(32.W), addSeg64(64))
  val addSeg32 = Mux(addSumSelQ === 0.U, Cat(0.U(1.W), p32a) +& Cat(0.U(1.W), q32a) +& carry64a,
    Mux(addSumSelQ === 1.U, Cat(0.U(1.W), p32a) +& Cat(0.U(1.W), ~q32a) +& carry64a,
      Cat(0.U(1.W), q32a) +& Cat(0.U(1.W), ~p32a) +& carry64a))
  val p16a = addMagAQ(239, 224); val q16a = addMagBQ(239, 224)
  val carry32a = Cat(0.U(16.W), addSeg32(32))
  val addSeg16 = Mux(addSumSelQ === 0.U, Cat(0.U(1.W), p16a) +& Cat(0.U(1.W), q16a) +& carry32a,
    Mux(addSumSelQ === 1.U, Cat(0.U(1.W), p16a) +& Cat(0.U(1.W), ~q16a) +& carry32a,
      Cat(0.U(1.W), q16a) +& Cat(0.U(1.W), ~p16a) +& carry32a))
  val p8aa = addMagAQ(247, 240); val q8aa = addMagBQ(247, 240)
  val carry16a = Cat(0.U(8.W), addSeg16(16))
  val addSeg8a = Mux(addSumSelQ === 0.U, Cat(0.U(1.W), p8aa) +& Cat(0.U(1.W), q8aa) +& carry16a,
    Mux(addSumSelQ === 1.U, Cat(0.U(1.W), p8aa) +& Cat(0.U(1.W), ~q8aa) +& carry16a,
      Cat(0.U(1.W), q8aa) +& Cat(0.U(1.W), ~p8aa) +& carry16a))
  val p8ba = addMagAQ(255, 248); val q8ba = addMagBQ(255, 248)
  val addSeg8b = Mux(addSumSelQ === 0.U, Cat(0.U(1.W), p8ba) +& Cat(0.U(1.W), q8ba) +& carry16a,
    Mux(addSumSelQ === 1.U, Cat(0.U(1.W), p8ba) +& Cat(0.U(1.W), ~q8ba) +& carry16a,
      Cat(0.U(1.W), q8ba) +& Cat(0.U(1.W), ~p8ba) +& carry16a))

  val addSumSignQ = RegInit(false.B)
  val addEqSignQ = RegInit(false.B)
  val addSignAQ = RegInit(false.B)
  val addSignBQ = RegInit(false.B)
  // Sign fix-up after the subtract magnitude settles.
  val addSumSign = WireDefault(addSumSignQ)
  when(addSum === 0.U) {
    addSumSign := Mux(addEqSignQ, addSignAQ,
      Mux(addSignAQ === addSignBQ, addSignAQ, rm === 2.U))
  }

  // --------------------------------------------------------------- multiply
  val mulSign = a.sign ^ b.sign
  val mulScale = a.exponent + b.exponent - Mux(d, 104.S, 46.S)
  val mulSpecialHit = WireDefault(false.B)
  val mulSpecialValue = WireDefault(canonicalNaN(d))
  val mulSpecialFlags = WireDefault(0.U(5.W))
  when(a.snan || b.snan) {
    mulSpecialHit := true.B; mulSpecialFlags := "b10000".U(5.W)
  }.elsewhen(a.nan || b.nan) {
    mulSpecialHit := true.B
  }.elsewhen((a.inf && b.zero) || (a.zero && b.inf)) {
    mulSpecialHit := true.B; mulSpecialFlags := "b10000".U(5.W)
  }.elsewhen(a.inf || b.inf) {
    mulSpecialHit := true.B; mulSpecialValue := infinity(mulSign, d)
  }.elsewhen(a.zero || b.zero) {
    mulSpecialHit := true.B; mulSpecialValue := signedZero(mulSign, d)
  }

  val mulAccum = RegInit(0.U(106.W))
  val mulCarryQ = RegInit(false.B)
  val mulTermQ = RegInit(0.U(32.W))
  val mulTermHiQ = RegInit(0.U(53.W))
  val mulAIndex = RegInit(0.U(2.W))
  val mulBIndex = RegInit(0.U(2.W))
  val mulFma = RegInit(false.B)

  val mulTerm = sigChunk(a.sig, mulAIndex) * sigChunk(b.sig, mulBIndex)
  val mulShift = (mulAIndex * 16.U) + (mulBIndex * 16.U)
  val mulTermShifted = MuxLookup(mulShift, Cat(0.U(96.W), mulTermQ))(Seq(
    16.U -> Cat(0.U(80.W), mulTermQ, 0.U(16.W)),
    32.U -> Cat(0.U(64.W), mulTermQ, 0.U(32.W)),
    48.U -> Cat(0.U(48.W), mulTermQ, 0.U(48.W)),
    64.U -> Cat(0.U(32.W), mulTermQ, 0.U(64.W)),
    80.U -> Cat(0.U(16.W), mulTermQ, 0.U(80.W)),
    96.U -> Cat(mulTermQ, 0.U(96.W))))
  val mulTermShiftedLo = mulTermShifted(52, 0)
  val mulTermShiftedHi = mulTermShifted(105, 53)
  // True carry out of the low 53-bit accumulation half; the upper half adds
  // it on the following step.
  val mulLowSum = Cat(0.U(1.W), mulAccum(52, 0)) +& Cat(0.U(1.W), mulTermShiftedLo)

  // ------------------------------------------------------------------ fma
  val fmaProductSign = a.sign ^ b.sign ^ negProduct
  val fmaCSign = c.sign ^ negC
  val fmaProductScale = a.exponent + b.exponent - Mux(d, 104.S, 46.S)
  val fmaCScale = c.exponent - Mux(d, 52.S, 23.S)
  val fmaCommonScale = Mux(fmaProductScale >= fmaCScale, fmaProductScale, fmaCScale)
  val fmaRoundScale = fmaCommonScale - 128.S

  val fmaSpecialHit = WireDefault(false.B)
  val fmaSpecialValue = WireDefault(canonicalNaN(d))
  val fmaSpecialFlags = WireDefault(0.U(5.W))
  when(a.snan || b.snan || c.snan || (a.inf && b.zero) || (a.zero && b.inf)) {
    fmaSpecialHit := true.B; fmaSpecialFlags := "b10000".U(5.W)
  }.elsewhen(a.nan || b.nan || c.nan) {
    fmaSpecialHit := true.B
  }.elsewhen((a.inf || b.inf) && c.inf && fmaProductSign =/= fmaCSign) {
    fmaSpecialHit := true.B; fmaSpecialFlags := "b10000".U(5.W)
  }.elsewhen(a.inf || b.inf) {
    fmaSpecialHit := true.B; fmaSpecialValue := infinity(fmaProductSign, d)
  }.elsewhen(c.inf) {
    fmaSpecialHit := true.B; fmaSpecialValue := infinity(fmaCSign, d)
  }

  val fmaProductValue = RegInit(0.U(106.W))
  val fmaProductScaleQ = RegInit(0.S(32.W)); val fmaCScaleQ = RegInit(0.S(32.W))
  val fmaCommonScaleQ = RegInit(0.S(32.W)); val fmaRoundScaleQ = RegInit(0.S(32.W))
  val fmaAlignAmtP = RegInit(0.S(32.W)); val fmaAlignAmtC = RegInit(0.S(32.W))
  val fmaProductSignQ = RegInit(false.B); val fmaCSignQ = RegInit(false.B)
  val fmaProductMag = RegInit(0.U(256.W)); val fmaCMag = RegInit(0.U(256.W))
  val fmaSum = RegInit(0.U(256.W))
  val fmaSumSelQ = RegInit(0.U(2.W))
  val fmaSumCarryQ = RegInit(false.B)
  val fmaSumQEqZero = RegInit(false.B)

  val fmaShiftAmtP = Mux(fmaAlignAmtP >= 0.S, fmaAlignAmtP.asUInt, 0.U(32.W))
  val fmaShiftAmtC = Mux(fmaAlignAmtC >= 0.S, fmaAlignAmtC.asUInt, 0.U(32.W))
  val fmaProductAligned = rightJam(Cat(0.U(22.W), fmaProductValue, 0.U(128.W)), fmaShiftAmtP)
  val fmaCAligned = rightJam(Cat(0.U(75.W), c.sig, 0.U(128.W)), fmaShiftAmtC)

  val fmaLoP = fmaProductMag(127, 0); val fmaLoC = fmaCMag(127, 0)
  val fmaSumLo = Mux(fmaSumSelQ === 0.U, Cat(0.U(1.W), fmaLoP) +& Cat(0.U(1.W), fmaLoC),
    Mux(fmaSumSelQ === 1.U, Cat(0.U(1.W), fmaLoP) +& Cat(0.U(1.W), ~fmaLoC) +& 1.U(129.W),
      Cat(0.U(1.W), fmaLoC) +& Cat(0.U(1.W), ~fmaLoP) +& 1.U(129.W)))

  val fp64 = fmaProductMag(191, 128); val fq64 = fmaCMag(191, 128)
  val fcarryIn = Cat(0.U(64.W), fmaSumCarryQ)
  val fmaSeg64 = Mux(fmaSumSelQ === 0.U, Cat(0.U(1.W), fp64) +& Cat(0.U(1.W), fq64) +& fcarryIn,
    Mux(fmaSumSelQ === 1.U, Cat(0.U(1.W), fp64) +& Cat(0.U(1.W), ~fq64) +& fcarryIn,
      Cat(0.U(1.W), fq64) +& Cat(0.U(1.W), ~fp64) +& fcarryIn))
  val fp32 = fmaProductMag(223, 192); val fq32 = fmaCMag(223, 192)
  val fcarry64 = Cat(0.U(32.W), fmaSeg64(64))
  val fmaSeg32 = Mux(fmaSumSelQ === 0.U, Cat(0.U(1.W), fp32) +& Cat(0.U(1.W), fq32) +& fcarry64,
    Mux(fmaSumSelQ === 1.U, Cat(0.U(1.W), fp32) +& Cat(0.U(1.W), ~fq32) +& fcarry64,
      Cat(0.U(1.W), fq32) +& Cat(0.U(1.W), ~fp32) +& fcarry64))
  val fp16 = fmaProductMag(239, 224); val fq16 = fmaCMag(239, 224)
  val fcarry32 = Cat(0.U(16.W), fmaSeg32(32))
  val fmaSeg16 = Mux(fmaSumSelQ === 0.U, Cat(0.U(1.W), fp16) +& Cat(0.U(1.W), fq16) +& fcarry32,
    Mux(fmaSumSelQ === 1.U, Cat(0.U(1.W), fp16) +& Cat(0.U(1.W), ~fq16) +& fcarry32,
      Cat(0.U(1.W), fq16) +& Cat(0.U(1.W), ~fp16) +& fcarry32))
  val fp8a = fmaProductMag(247, 240); val fq8a = fmaCMag(247, 240)
  val fcarry16 = Cat(0.U(8.W), fmaSeg16(16))
  val fmaSeg8a = Mux(fmaSumSelQ === 0.U, Cat(0.U(1.W), fp8a) +& Cat(0.U(1.W), fq8a) +& fcarry16,
    Mux(fmaSumSelQ === 1.U, Cat(0.U(1.W), fp8a) +& Cat(0.U(1.W), ~fq8a) +& fcarry16,
      Cat(0.U(1.W), fq8a) +& Cat(0.U(1.W), ~fp8a) +& fcarry16))
  val fp8b = fmaProductMag(255, 248); val fq8b = fmaCMag(255, 248)
  val fmaSeg8b = Mux(fmaSumSelQ === 0.U, Cat(0.U(1.W), fp8b) +& Cat(0.U(1.W), fq8b) +& fcarry16,
    Mux(fmaSumSelQ === 1.U, Cat(0.U(1.W), fp8b) +& Cat(0.U(1.W), ~fq8b) +& fcarry16,
      Cat(0.U(1.W), fq8b) +& Cat(0.U(1.W), ~fp8b) +& fcarry16))

  val fmaSumSign = WireDefault(fmaProductSignQ)
  when(fmaSumSelQ === 2.U) { fmaSumSign := fmaCSignQ }
  when(fmaSumQEqZero) {
    fmaSumSign := Mux(fmaProductSignQ === fmaCSignQ, fmaProductSignQ, rm === 2.U)
  }

  // ------------------------------------------------------ response assembly
  io.req_ready := state === stateIdle
  io.resp_valid := (state === stateAddSum5) ||
    (state === stateMulDone && !mulFma) ||
    (state === stateFmaSum5) ||
    (state === stateAddPrep && addSpecialHit) ||
    (state === stateMulProduct && mulSpecialHit) ||
    (state === stateFmaProduct && fmaSpecialHit)
  // The result is assembled from the pipeline registers in the cycle the
  // producing state is entered, which keeps the FPU's latency unchanged.
  val respResult = Wire(new FPUIntermediate)
  respResult := 0.U.asTypeOf(respResult)
  when(state === stateAddSum5) {
    respResult.direct := false.B
    respResult.sign := addSumSign
    respResult.magnitude := addSum
    respResult.scale := addRoundScale
  }.elsewhen(state === stateMulDone) {
    respResult.direct := false.B
    respResult.sign := mulSign
    respResult.magnitude := mulAccum
    respResult.scale := mulScale
  }.elsewhen(state === stateFmaSum5) {
    respResult.direct := false.B
    respResult.sign := fmaSumSign
    respResult.magnitude := fmaSum
    respResult.scale := fmaRoundScaleQ
  }.elsewhen(state === stateAddPrep && addSpecialHit) {
    respResult.direct := true.B
    respResult.value := addSpecialValue
    respResult.flags := addSpecialFlags
    respResult.sign := false.B
    respResult.magnitude := 0.U
    respResult.scale := 0.S
  }.elsewhen(state === stateMulProduct && mulSpecialHit) {
    respResult.direct := mulSpecialHit
    respResult.value := mulSpecialValue
    respResult.flags := mulSpecialFlags
    respResult.sign := mulSign
    respResult.magnitude := 0.U
    respResult.scale := mulScale
  }.elsewhen(state === stateFmaProduct && fmaSpecialHit) {
    respResult.direct := true.B
    respResult.value := fmaSpecialValue
    respResult.flags := fmaSpecialFlags
    respResult.sign := false.B
    respResult.magnitude := 0.U
    respResult.scale := 0.S
  }
  io.resp_result := respResult

  // --------------------------------------------------------------- sequence
  switch(state) {
    is(stateIdle) {
      when(io.req_valid) {
        a := io.req_a
        b := io.req_b
        c := io.req_c
        classQ := io.req_class
        d := io.req_d
        rm := io.req_rm
        negProduct := io.req_neg_product
        negC := io.req_neg_c
        subtract := io.req_class === 1.U
        when(io.req_class === 2.U) { state := stateMulProduct }
          .elsewhen(io.req_class === 3.U) { state := stateFmaProduct }
          .otherwise { state := stateAddPrep }
      }
    }
    is(stateAddPrep) {
      when(addSpecialHit) {
        // Response is presented combinationally this cycle.
        when(io.resp_ready) { state := stateIdle }
      }.otherwise {
        addScaleAQ := addScaleA
        addScaleBQ := addScaleB
        state := stateAddScale
      }
    }
    is(stateAddScale) {
      addCommonScaleQ := addCommonScale
      state := stateAddAlign
    }
    is(stateAddAlign) {
      addAlignAmtA := addCommonScaleQ - addScaleAQ
      addAlignAmtB := addCommonScaleQ - addScaleBQ
      state := stateAddShift
    }
    is(stateAddShift) {
      addMagAQ := addMagA
      addMagBQ := addMagB
      state := stateAddCmp
    }
    is(stateAddCmp) {
      addEqSignQ := a.sign === addBSign
      addSignAQ := a.sign
      addSignBQ := addBSign
      addSumSelQ := addSumSel
      addSumSignQ := Mux(addSumSel === 0.U, a.sign,
        Mux(addSumSel === 1.U, a.sign, addBSign))
      state := stateAddSum0
    }
    is(stateAddSum0) {
      addSumCarryQ := addSumLo(128)
      addSum := addSumLo(127, 0)
      state := stateAddSum1
    }
    is(stateAddSum1) {
      addSum := Cat(addSum(255, 224), addSeg32(31, 0), addSeg64(63, 0), addSum(127, 0))
      addSumCarryQ := addSeg32(32)
      state := stateAddSum2
    }
    is(stateAddSum2) {
      addSum := Cat(addSum(255, 240), addSeg16(15, 0), addSum(223, 0))
      addSumCarryQ := addSeg16(16)
      state := stateAddSum3
    }
    is(stateAddSum3) {
      addSum := Cat(addSum(255, 248), addSeg8a(7, 0), addSum(239, 0))
      addSumCarryQ := addSeg8a(8)
      state := stateAddSum4
    }
    is(stateAddSum4) {
      // The carry out of bit 255 is dropped, as in the reference.
      addSum := Cat(addSeg8b(7, 0), addSum(247, 0))
      state := stateAddSum5
    }
    is(stateAddSum5) {
      when(io.resp_ready) { state := stateIdle }
    }
    is(stateMulProduct) {
      mulFma := false.B
      mulAccum := 0.U
      mulAIndex := 0.U
      mulBIndex := 0.U
      when(mulSpecialHit) {
        when(io.resp_ready) { state := stateIdle }
      }.otherwise { state := stateMulTerm }
    }
    is(stateMulTerm) {
      mulTermQ := mulTerm
      state := stateMulShift
    }
    is(stateMulShift) {
      mulTermHiQ := mulTermShiftedHi
      state := stateMulAccLo
    }
    is(stateMulAccLo) {
      mulAccum := Cat(mulAccum(105, 53), mulLowSum(52, 0))
      mulCarryQ := mulLowSum(53)
      state := stateMulAccHi
    }
    is(stateMulAccHi) {
      val hiSum = mulAccum(105, 53) +& mulTermHiQ +& mulCarryQ
      mulAccum := Cat(hiSum(52, 0), mulAccum(52, 0))
      when(mulAIndex === 3.U && mulBIndex === 3.U) {
        state := stateMulDone
      }.elsewhen(mulBIndex =/= 3.U) {
        state := stateMulTerm
        mulBIndex := mulBIndex + 1.U
      }.otherwise {
        state := stateMulTerm
        mulBIndex := 0.U
        mulAIndex := mulAIndex + 1.U
      }
    }
    is(stateMulDone) {
      when(mulFma) {
        fmaProductValue := mulAccum
        state := stateFmaSpecial
      }.elsewhen(io.resp_ready) {
        state := stateIdle
      }
    }
    is(stateFmaProduct) {
      mulFma := true.B
      mulAccum := 0.U
      mulAIndex := 0.U
      mulBIndex := 0.U
      when(fmaSpecialHit) {
        when(io.resp_ready) { state := stateIdle }
      }.otherwise { state := stateMulTerm }
    }
    // The product register value is only consumed from FMA_SPECIAL onward.
    is(stateFmaSpecial) {
      fmaProductScaleQ := fmaProductScale
      fmaCScaleQ := fmaCScale
      fmaProductSignQ := fmaProductSign
      fmaCSignQ := fmaCSign
      fmaRoundScaleQ := fmaRoundScale
      state := stateFmaScale0
    }
    is(stateFmaScale0) {
      fmaCommonScaleQ := fmaCommonScale
      state := stateFmaScale1
    }
    is(stateFmaScale1) {
      fmaAlignAmtP := fmaCommonScaleQ - fmaProductScaleQ
      fmaAlignAmtC := fmaCommonScaleQ - fmaCScaleQ
      state := stateFmaAlignP
    }
    is(stateFmaAlignP) {
      fmaProductMag := fmaProductAligned
      state := stateFmaAlignC
    }
    is(stateFmaAlignC) {
      fmaCMag := fmaCAligned
      state := stateFmaCmp
    }
    is(stateFmaCmp) {
      when(fmaProductSignQ === fmaCSignQ) { fmaSumSelQ := 0.U }
        .elsewhen(fmaProductMag >= fmaCMag) { fmaSumSelQ := 1.U }
        .otherwise { fmaSumSelQ := 2.U }
      state := stateFmaSum0
    }
    is(stateFmaSum0) {
      fmaSumCarryQ := fmaSumLo(128)
      fmaSum := fmaSumLo(127, 0)
      fmaSumQEqZero := fmaProductMag === fmaCMag
      state := stateFmaSum1
    }
    is(stateFmaSum1) {
      fmaSum := Cat(fmaSum(255, 224), fmaSeg32(31, 0), fmaSeg64(63, 0), fmaSum(127, 0))
      fmaSumCarryQ := fmaSeg32(32)
      state := stateFmaSum2
    }
    is(stateFmaSum2) {
      fmaSum := Cat(fmaSum(255, 240), fmaSeg16(15, 0), fmaSum(223, 0))
      fmaSumCarryQ := fmaSeg16(16)
      state := stateFmaSum3
    }
    is(stateFmaSum3) {
      fmaSum := Cat(fmaSum(255, 248), fmaSeg8a(7, 0), fmaSum(239, 0))
      fmaSumCarryQ := fmaSeg8a(8)
      state := stateFmaSum4
    }
    is(stateFmaSum4) {
      // The carry out of bit 255 is dropped, as in the reference.
      fmaSum := Cat(fmaSeg8b(7, 0), fmaSum(247, 0))
      state := stateFmaSum5
    }
    is(stateFmaSum5) {
      when(io.resp_ready) { state := stateIdle }
    }
  }
}

object GenerateFPUArithmetic extends App {
  ChiselStage.emitSystemVerilogFile(
    new FPUArithmetic,
    args = args,
    firtoolOpts = Array("-disable-all-randomization", "-strip-debug-info")
  )
}
