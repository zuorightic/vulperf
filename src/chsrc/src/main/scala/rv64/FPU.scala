package rv64

import chisel3._
import chisel3.util._
import _root_.circt.stage.ChiselStage

class FPOperand extends Bundle {
  val sign = Bool(); val zero = Bool(); val inf = Bool(); val nan = Bool(); val snan = Bool()
  val exponent = SInt(32.W); val sig = UInt(53.W); val raw = UInt(64.W)
}
class FPUIntermediate extends Bundle {
  val direct = Bool(); val value = UInt(64.W); val flags = UInt(5.W)
  val sign = Bool(); val magnitude = UInt(256.W); val scale = SInt(32.W)
}
class FPUIO extends Bundle {
  val s1_valid = Input(Bool()); val s1_ready = Output(Bool())
  val s1_inst = Input(UInt(32.W)); val s1_rs1 = Input(UInt(64.W)); val s1_rs2 = Input(UInt(64.W)); val s1_rs3 = Input(UInt(64.W)); val s1_frm = Input(UInt(8.W))
  val sn_valid = Input(Bool()); val sn_ready = Output(Bool()); val sn_result = Output(UInt(64.W)); val sn_fflags = Output(UInt(5.W)); val busy = Output(Bool())
}

/** Handwritten, synthesizable RV64FD FPU matching svsrcnew/FPU.sv.
  *
  * Operand unpacking and the shared normalize/round/encode path live here;
  * the FADD/FSUB, FMUL and fused multiply-add pipeline is the FPUArithmetic
  * child, and the 64-step divider/square-rooter stays FPDivSqrt.  Every long
  * combinational cone of the previous three-stage design is split into
  * explicit one-step-per-clock states.
  */
class FPU extends Module {
  val io = IO(new FPUIO)
  private val NV = "b10000".U(5.W); private val DZ = "b01000".U(5.W)
  private val OFNX = "b00101".U(5.W)
  def zero(sign: Bool, d: Bool) = Mux(d, Cat(sign, 0.U(63.W)), Cat("hffffffff".U(32.W), sign, 0.U(31.W)))
  def infinity(sign: Bool, d: Bool) = Mux(d, Cat(sign, "h7ff".U(11.W), 0.U(52.W)), Cat("hffffffff".U(32.W), sign, "hff".U(8.W), 0.U(23.W)))
  def canonicalNaN(d: Bool) = Mux(d, "h7ff8000000000000".U(64.W), "hffffffff7fc00000".U(64.W))
  def box(raw: UInt, d: Bool) = Mux(d, raw, Cat("hffffffff".U(32.W), raw(31,0)))

  def decode(bits: UInt, d: Bool): FPOperand = {
    val raw = Mux(!d && bits(63,32) =/= "hffffffff".U, "h000000007fc00000".U(64.W), bits)
    val r = Wire(new FPOperand); r := 0.U.asTypeOf(r); r.raw := Mux(d, raw, Cat(0.U(32.W),raw(31,0)))
    val de = raw(62,52); val se = raw(30,23)
    r.sign := Mux(d,raw(63),raw(31))
    r.zero := Mux(d,raw(62,0)===0.U,raw(30,0)===0.U)
    r.inf := Mux(d,raw(62,0)==="h7ff0000000000000".U,raw(30,0)==="h7f800000".U)
    r.nan := Mux(d,de === "h7ff".U && raw(51,0).orR,se === "hff".U && raw(22,0).orR)
    r.snan := Mux(d,r.nan && !raw(51),r.nan && !raw(22))
    r.exponent := Mux(d, Mux(de===0.U,(-1022).S(32.W),de.zext-1023.S(32.W)), Mux(se===0.U,(-126).S(32.W),se.zext-127.S(32.W)))
    r.sig := Mux(d,Cat(de=/=0.U,raw(51,0)),Cat(0.U(29.W),se=/=0.U,raw(22,0)))
    r
  }

  private val states = Enum(32)
  val stateIdle = states(0)
  val stateCompute = states(1)
  val stateArithWait = states(2)
  val stateCvtPrep = states(3)
  val stateCvtShift = states(4)
  val stateCvtGs = states(5)
  val stateCvtRnd = states(6)
  val stateCvtRndHi = states(7)
  val stateCvtLimit = states(8)
  val stateDivPrespec0 = states(9)
  val stateDivPrespec1 = states(10)
  val stateDivStart = states(11)
  val stateIterate = states(12)
  val statePackIn = states(13)
  val statePackLod = states(14)
  val statePackExp = states(15)
  val statePackS0 = states(16)
  val statePackShift = states(17)
  val statePackShift1 = states(18)
  val statePackShift2 = states(19)
  val statePackShift4 = states(20)
  val statePackShift8 = states(21)
  val statePackShift16 = states(22)
  val statePackShift32 = states(23)
  val statePackShift64 = states(24)
  val statePackShift128 = states(25)
  val statePackS2 = states(26)
  val statePackS3 = states(27)
  val statePackS3High = states(28)
  val statePackS4 = states(29)
  val statePackS5 = states(30)
  val stateResponse = states(31)

  val state=RegInit(stateIdle)
  val inst=RegInit(0.U(32.W)); val raw=RegInit(0.U(64.W)); val isDouble=RegInit(false.B); val rm=RegInit(0.U(3.W))
  val a=RegInit(0.U.asTypeOf(new FPOperand)); val b=RegInit(0.U.asTypeOf(new FPOperand)); val c=RegInit(0.U.asTypeOf(new FPOperand))
  val computed=RegInit(0.U.asTypeOf(new FPUIntermediate))
  val responseValue=RegInit(0.U(64.W)); val responseFlags=RegInit(0.U(5.W))
  val divSpecQ=RegInit(false.B); val divSpecValueQ=RegInit(0.U(64.W)); val divSpecFlagsQ=RegInit(0.U(5.W))
  val cvtMagnitudeReg=RegInit(0.U(256.W)); val cvtScaleReg=RegInit(0.S(32.W))
  val cvtIntegerMagReg=RegInit(0.U(256.W)); val cvtShiftReg=RegInit(0.S(32.W))
  val cvtInvalidReg=RegInit(false.B); val cvtGuardReg=RegInit(false.B)
  val cvtStickyReg=RegInit(false.B); val cvtInexactReg=RegInit(false.B)
  val cvtSignQReg=RegInit(false.B); val cvtIncrementQ=RegInit(false.B)
  val packDirectReg=RegInit(false.B); val packValueReg=RegInit(0.U(64.W))
  val packFlagsReg=RegInit(0.U(5.W)); val packSignReg=RegInit(false.B)
  val packScaleReg=RegInit(0.S(32.W))
  val packMagnitudeReg=RegInit(0.U(256.W)); val packShiftedReg=RegInit(0.U(256.W))
  val packRoundedReg=RegInit(0.U(256.W)); val packExponentReg=RegInit(0.S(32.W))
  val packShiftRight=RegInit(false.B); val packShiftWide=RegInit(false.B)
  val packShiftExact=RegInit(false.B); val packShiftRemaining=RegInit(0.U(32.W))
  val packGuardReg=RegInit(false.B); val packStickyQReg=RegInit(false.B)
  val packInexactReg=RegInit(false.B); val packIncrementQ=RegInit(false.B)
  val pack0MsbQ=RegInit(0.U(8.W)); val pack0TargetScaleQ=RegInit(0.S(32.W))


  val opcode=inst(6,0); val operation=inst(31,27); val funct3=inst(14,12); val funct7=inst(31,25)
  val fused=opcode=== "h43".U||opcode==="h47".U||opcode==="h4b".U||opcode==="h4f".U
  val divop=opcode==="h53".U&&operation===3.U; val sqrtop=opcode==="h53".U&&operation===11.U
  val inputFused=io.s1_inst(6,0)==="h43".U||io.s1_inst(6,0)==="h47".U||io.s1_inst(6,0)==="h4b".U||io.s1_inst(6,0)==="h4f".U
  val inputD=Mux(inputFused,io.s1_inst(26,25)===1.U,io.s1_inst(25)); val inputRM=Mux(io.s1_inst(14,12)===7.U,io.s1_frm,Cat(0.U(5.W),io.s1_inst(14,12))); val effectiveRM=Mux(inputRM<=4.U,inputRM(2,0),0.U)
  io.busy:=state=/=stateIdle; io.s1_ready:=state===stateIdle; io.sn_ready:=state===stateResponse
  io.sn_result:=responseValue; io.sn_fflags:=responseFlags

  // Arithmetic submodule request class.
  val arithClass=Mux(fused,3.U(2.W),Mux(operation===2.U,2.U(2.W),Mux(operation===1.U,1.U(2.W),0.U(2.W))))
  val arithClassValid=fused||operation===0.U||operation===1.U||operation===2.U

  // Div/Sqrt pre-special: same priority as FPUDivSqrtPrepare, including
  // negative quiet NaNs.
  val prepareSign=Mux(sqrtop,false.B,a.sign^b.sign)
  val prepareScale=Mux(sqrtop,a.exponent-Mux(isDouble,52.S,23.S),a.exponent-b.exponent)
  val immediate=WireDefault(true.B)
  val prepared=WireDefault(canonicalNaN(isDouble))
  val pf=WireDefault(0.U(5.W))
  when(sqrtop) {
    when(a.snan) { pf:=NV }
      .elsewhen(a.nan) { pf:=0.U }
      .elsewhen(a.sign && !a.zero) { pf:=NV }
      .elsewhen(a.inf) { prepared:=infinity(false.B,isDouble) }
      .elsewhen(a.zero) { prepared:=zero(a.sign,isDouble) }
      .otherwise { immediate:=false.B }
  }.otherwise {
    when(a.snan||b.snan) { pf:=NV }
      .elsewhen(a.nan||b.nan) { pf:=0.U }
      .elsewhen((a.zero&&b.zero)||(a.inf&&b.inf)) { pf:=NV }
      .elsewhen(a.inf) { prepared:=infinity(prepareSign,isDouble) }
      .elsewhen(b.inf) { prepared:=zero(prepareSign,isDouble) }
      .elsewhen(b.zero) { prepared:=infinity(prepareSign,isDouble); pf:=DZ }
      .elsewhen(a.zero) { prepared:=zero(prepareSign,isDouble) }
      .otherwise { immediate:=false.B }
  }

  val child=Module(new FPDivSqrt)
  child.io.req_valid:=state===stateDivStart&&(divop||sqrtop) && !immediate
  child.io.req_sqrt:=sqrtop; child.io.req_sign:=prepareSign
  child.io.req_significand_a:=Cat(0.U(11.W),a.sig); child.io.req_significand_b:=Cat(0.U(11.W),b.sig)
  child.io.req_scale:=prepareScale
  child.io.resp_ready:=state===stateIterate

  val arithmetic=Module(new FPUArithmetic)
  arithmetic.io.req_valid:=state===stateCompute&&arithClassValid
  arithmetic.io.req_class:=arithClass
  arithmetic.io.req_neg_product:=opcode==="h4b".U||opcode==="h4f".U
  arithmetic.io.req_neg_c:=opcode==="h47".U||opcode==="h4f".U
  arithmetic.io.req_d:=isDouble
  arithmetic.io.req_rm:=rm
  arithmetic.io.req_a:=a; arithmetic.io.req_b:=b; arithmetic.io.req_c:=c
  arithmetic.io.resp_ready:=state===stateArithWait

  // Stage 2 for the non-arithmetic remainder (misc ops).
  def misc(aIn:FPOperand,bIn:FPOperand,op:UInt,f3:UInt,rw:UInt,d:Bool):FPUIntermediate={
    val signMask=Mux(d,"h8000000000000000".U(64.W),"h0000000080000000".U(64.W)); val ma=aIn.raw & ~signMask; val mb=bIn.raw & ~signMask
    val eq=(aIn.zero&&bIn.zero)||(aIn.raw===bIn.raw); val lt = !(aIn.zero&&bIn.zero)&&Mux(aIn.sign=/=bIn.sign,aIn.sign,Mux(aIn.sign,ma>mb,ma<mb))
    val picked=Mux(f3===0.U,bIn.sign,Mux(f3===1.U,!bIn.sign,aIn.sign^bIn.sign))
    val cls = Mux(aIn.inf, Mux(aIn.sign,0.U,7.U),
      Mux(aIn.nan, Mux(aIn.snan,8.U,9.U),
        Mux(aIn.zero, Mux(aIn.sign,3.U,4.U),
          Mux(Mux(d,aIn.raw(62,52)===0.U,aIn.raw(30,23)===0.U), Mux(aIn.sign,2.U,5.U), Mux(aIn.sign,1.U,6.U)))))
    val sgnj=box((ma | Mux(picked,signMask,0.U)),d)
    val minmax = Mux(aIn.nan&&bIn.nan,canonicalNaN(d),
      Mux(aIn.nan,bIn.raw,Mux(bIn.nan,aIn.raw,
        Mux(aIn.zero&&bIn.zero,zero(Mux(f3===1.U,aIn.sign&&bIn.sign,aIn.sign||bIn.sign),d),
          Mux(Mux(f3===1.U,!lt && !eq,lt),aIn.raw,bIn.raw)))))
    val compareBit = Mux(f3===2.U,eq,Mux(f3===1.U,lt,lt||eq))
    val cmp = Mux(aIn.nan||bIn.nan,0.U(64.W),Cat(0.U(63.W),compareBit))
    val cmpFlags=Mux(aIn.nan||bIn.nan,Mux(f3=/=2.U||aIn.snan||bIn.snan,NV,0.U),0.U)
    val result=MuxLookup(op,canonicalNaN(d))(Seq(
      4.U->sgnj,5.U->box(minmax,d),20.U->cmp,28.U->Mux(f3===1.U,1.U(64.W)<<cls,Mux(d,rw,Cat(Fill(32,rw(31)),rw(31,0)))),30.U->box(rw,d)))
    val flags=MuxLookup(op,NV)(Seq(4.U->0.U,5.U->Mux(aIn.snan||bIn.snan,NV,0.U),20.U->cmpFlags,28.U->0.U,30.U->0.U))
    val r=Wire(new FPUIntermediate); r:=0.U.asTypeOf(r)
    r.direct:=true.B; r.value:=result; r.flags:=flags
    r
  }
  val miscNext=misc(a,b,operation,funct3,raw,isDouble)

  // ------------------------------------------------------- conversion logic
  val cvtSourceDouble=WireDefault(isDouble); val cvtDestDouble=WireDefault(isDouble)
  when(operation===8.U) {
    cvtSourceDouble := !funct7(0)
    cvtDestDouble := funct7(0)
  }
  val wordInt=inst(24,20)===0.U||inst(24,20)===1.U
  val unsignedInt=inst(24,20)===1.U||inst(24,20)===3.U
  val intBits=raw & Mux(wordInt,"h00000000ffffffff".U(64.W),Fill(64,1.U(1.W)))

  val cvtPrepMagnitude=WireDefault(Cat(0.U(203.W),a.sig))
  val cvtPrepScale=WireDefault(a.exponent-Mux(cvtSourceDouble,52.S,23.S))
  val cvtPrepInvalid=WireDefault(a.nan||a.inf)
  val cvtPrepSign=WireDefault(a.sign)
  val cvtPrepDirect=WireDefault(true.B)
  val cvtDirectValue=WireDefault(canonicalNaN(isDouble))
  val cvtPrepDirectFlags=WireDefault("h10".U(5.W))
  when(operation===8.U) {
    cvtDirectValue := canonicalNaN(cvtDestDouble)
    cvtPrepDirectFlags := Mux(a.snan,"h10".U(5.W),0.U(5.W))
    when(a.nan) { cvtPrepDirect := true.B }
      .elsewhen(a.inf) { cvtDirectValue := infinity(a.sign,cvtDestDouble) }
      .elsewhen(a.zero) { cvtDirectValue := zero(a.sign,cvtDestDouble) }
      .otherwise { cvtPrepDirect := false.B }
  }.elsewhen(operation===26.U) {
    cvtPrepDirect := false.B
    cvtPrepSign := !unsignedInt && Mux(wordInt,intBits(31),intBits(63))
    val absBits=Mux(cvtPrepSign,(0.U(64.W)-intBits)&Mux(wordInt,"h00000000ffffffff".U(64.W),Fill(64,1.U(1.W))),intBits)
    cvtPrepMagnitude := Cat(0.U(192.W),absBits)
    cvtPrepScale := 0.S
  }

  val cvtShiftAmt=Mux(cvtScaleReg >= 0.S, 0.U(9.W), Mux(-cvtScaleReg >= 256.S, 256.U(9.W), (-cvtScaleReg).asUInt(8,0)))
  val cvtShiftedComb=WireDefault(0.U(256.W))
  val cvtShiftComb=WireDefault(0.S(32.W))
  when(cvtScaleReg >= 0.S) {
    val amt=Mux(cvtScaleReg >= 256.S, 255.U(9.W), cvtScaleReg.asUInt(8,0))
    cvtShiftedComb := (cvtMagnitudeReg << amt)(255,0)
  }.otherwise {
    cvtShiftedComb := Mux((-cvtScaleReg) < 256.S, cvtMagnitudeReg >> cvtShiftAmt, 0.U(256.W))
    cvtShiftComb := (-cvtScaleReg)
  }
  val cvtCarryLo=cvtIncrementQ && cvtIntegerMagReg(31,0)===0.U

  // Sticky uses the registered shift amount; OR of the magnitude bits below
  // the guard bit.
  val cvtShiftClamp=Mux(cvtShiftReg > 256.S, 256.U(9.W), Mux(cvtShiftReg < 0.S, 0.U(9.W), cvtShiftReg.asUInt(8,0)))
  val cvtStickyComb=Mux(cvtShiftReg > 256.S, cvtMagnitudeReg.orR,
    Mux(cvtShiftReg =/= 0.S, (Reverse(cvtMagnitudeReg) >> (257.U - cvtShiftClamp)).orR, false.B))
  val cvtGuardComb=Mux(cvtShiftReg =/= 0.S && cvtShiftReg <= 256.S,
    (cvtMagnitudeReg >> (cvtShiftClamp - 1.U))(0), false.B)
  val cvtInexactComb=cvtGuardComb || cvtStickyComb
  val cvtIncrementComb=(rm===0.U&&cvtGuardComb&&(cvtStickyComb||cvtIntegerMagReg(0)))||
    (rm===2.U&&a.sign&&cvtInexactComb)||(rm===3.U && !a.sign && cvtInexactComb)||(rm===4.U&&cvtGuardComb)

  val cvtWidth=Mux(wordInt,32.U(7.W),64.U(7.W))
  val cvtSignedLimit=(1.U(256.W)<<cvtWidth)(255,0)
  val cvtUnsignedLimit=((1.U(256.W)<<cvtWidth)-1.U)(255,0)
  val cvtLimitInvalid=WireDefault(cvtInvalidReg)
  when(unsignedInt) {
    when((a.sign && cvtIntegerMagReg.orR) || cvtIntegerMagReg > cvtUnsignedLimit) { cvtLimitInvalid := true.B }
  }.elsewhen((!a.sign && cvtIntegerMagReg >= cvtSignedLimit) || (a.sign && cvtIntegerMagReg > cvtSignedLimit)) {
    cvtLimitInvalid := true.B
  }
  // Final encoding: negative results are negated and then sign-extended for
  // the word cases, exactly as the single-cycle converter encoded them.
  val cvtNegValue=Mux(cvtSignQReg,0.U(64.W)-cvtIntegerMagReg(63,0),cvtIntegerMagReg(63,0))
  val cvtSatValue=Mux(cvtLimitInvalid,
    Mux(unsignedInt,
      Mux(a.sign && !a.nan, 0.U(64.W), Mux(wordInt,"h00000000ffffffff".U(64.W),Fill(64,1.U(1.W)))),
      Mux(a.sign && !a.nan,
        Mux(wordInt,"h0000000080000000".U(64.W),"h8000000000000000".U(64.W)),
        Mux(wordInt,"h000000007fffffff".U(64.W),"h7fffffffffffffff".U(64.W)))),
    cvtNegValue)
  val cvtFinalValue=Mux(wordInt,Cat(Fill(32,cvtSatValue(31)),cvtSatValue(31,0)),cvtSatValue)
  val cvtFinalFlags=Mux(cvtLimitInvalid,"h10".U(5.W),Cat(0.U(4.W),cvtInexactReg))

  // ------------------------------------------------------------- pack logic
  val packPrecision=Mux(isDouble,53.U(7.W),24.U(7.W))
  val packFractionBits=packPrecision-1.U
  val packEmin=Mux(isDouble,(-1022).S(32.W),(-126).S(32.W))
  val packEmax=Mux(isDouble,1023.S(32.W),127.S(32.W))
  val packBias=Mux(isDouble,1023.S(32.W),127.S(32.W))
  val pack0ExponentComb=packScaleReg +% pack0MsbQ.zext
  val pack0TargetScale=WireDefault(packEmin -% packFractionBits.asSInt)
  when(packExponentReg >= packEmin) { pack0TargetScale := packExponentReg -% packFractionBits.asSInt }
  val pack0SignedShift=pack0TargetScaleQ -% packScaleReg

  val pack3Increment=(rm===0.U&&packGuardReg&&(packStickyQReg||packRoundedReg(0)))||
    (rm===2.U&&packSignReg&&(packGuardReg||packStickyQReg))||
    (rm===3.U && !packSignReg && (packGuardReg||packStickyQReg))||
    (rm===4.U&&packGuardReg)

  val pack4Rounded=WireDefault(packRoundedReg)
  val pack4Exponent=WireDefault(packExponentReg)
  when(packRoundedReg(packPrecision)) {
    pack4Rounded := packRoundedReg >> 1
    pack4Exponent := packExponentReg +% 1.S
  }

  val pack5Normal=packRoundedReg(packFractionBits)
  val pack5Flags=WireDefault(Cat(0.U(3.W),(!pack5Normal&&packInexactReg).asUInt,packInexactReg.asUInt))
  val pack5Value=WireDefault(Mux(isDouble,Cat(packSignReg,0.U(63.W)),Cat("hffffffff".U(32.W),packSignReg,0.U(31.W))))
  when(packExponentReg > packEmax) {
    pack5Flags := OFNX
    when(rm===0.U||rm===4.U||(rm===3.U && !packSignReg)||(rm===2.U&&packSignReg)) {
      pack5Value := Mux(isDouble,Cat(packSignReg,"h7ff".U(11.W),0.U(52.W)),
        Cat("hffffffff".U(32.W),packSignReg,"hff".U(8.W),0.U(23.W)))
    }.otherwise {
      pack5Value := Mux(isDouble,Cat(packSignReg,"h7fe".U(11.W),Fill(52,1.U)),
        Cat("hffffffff".U(32.W),packSignReg,"hfe".U(8.W),Fill(23,1.U)))
    }
  }.elsewhen(isDouble) {
    val doubleExp=Mux(pack5Normal,(Mux(packExponentReg<packEmin,packEmin,packExponentReg)+packBias).asUInt(10,0),0.U(11.W))
    pack5Value := Cat(packSignReg,doubleExp,packRoundedReg(51,0))
  }.otherwise {
    val singleExp=Mux(pack5Normal,(Mux(packExponentReg<packEmin,packEmin,packExponentReg)+packBias).asUInt(7,0),0.U(8.W))
    pack5Value := Cat("hffffffff".U(32.W),packSignReg,singleExp,packRoundedReg(22,0))
  }
  val packedFlags=WireDefault(packFlagsReg); val packedValue=WireDefault(packValueReg)
  when(!packDirectReg) { packedFlags := pack5Flags; packedValue := pack5Value }

  // ----------------------------------------------------------- state machine
  // Ten-bit {valid, value[7:0]} positions for the hierarchical highest-set-bit
  // search over 16-bit chunks.
  def highestSetBit(value: UInt): UInt = {
    val chunkValid = Wire(Vec(16, Bool()))
    val chunkPos = Wire(Vec(16, UInt(8.W)))
    for (chunkIndex <- 0 until 16) {
      chunkValid(chunkIndex) := false.B
      chunkPos(chunkIndex) := 0.U
      for (bitIndex <- 0 until 16) {
        when(value(chunkIndex*16+bitIndex)) {
          chunkValid(chunkIndex) := true.B
          chunkPos(chunkIndex) := (chunkIndex*16+bitIndex).U(8.W)
        }
      }
    }
    val pairValid = Wire(Vec(8, Bool())); val pairPos = Wire(Vec(8, UInt(8.W)))
    for (pairIndex <- 0 until 8) {
      pairValid(pairIndex) := chunkValid(2*pairIndex+1) || chunkValid(2*pairIndex)
      pairPos(pairIndex) := Mux(chunkValid(2*pairIndex+1), chunkPos(2*pairIndex+1), chunkPos(2*pairIndex))
    }
    val quadValid = Wire(Vec(4, Bool())); val quadPos = Wire(Vec(4, UInt(8.W)))
    for (quadIndex <- 0 until 4) {
      quadValid(quadIndex) := pairValid(2*quadIndex+1) || pairValid(2*quadIndex)
      quadPos(quadIndex) := Mux(pairValid(2*quadIndex+1), pairPos(2*quadIndex+1), pairPos(2*quadIndex))
    }
    val octetValid = Wire(Vec(2, Bool())); val octetPos = Wire(Vec(2, UInt(8.W)))
    for (octetIndex <- 0 until 2) {
      octetValid(octetIndex) := quadValid(2*octetIndex+1) || quadValid(2*octetIndex)
      octetPos(octetIndex) := Mux(quadValid(2*octetIndex+1), quadPos(2*octetIndex+1), quadPos(2*octetIndex))
    }
    Mux(octetValid(1), octetPos(1), Mux(octetValid(0), octetPos(0), 0.U(8.W)))
  }

  when(state===stateIdle && io.s1_valid) {
    // Stage 1: decode/unpack, then register operands and controls.
    a:=decode(io.s1_rs1,Mux(!inputFused&&io.s1_inst(31,27)===8.U,!inputD,inputD))
    b:=decode(io.s1_rs2,inputD); c:=decode(io.s1_rs3,inputD)
    inst:=io.s1_inst; raw:=io.s1_rs1; isDouble:=inputD; rm:=effectiveRM
    state:=stateCompute
  }.elsewhen(state===stateCompute) {
    when(divop||sqrtop) { state:=stateDivPrespec0 }
      .elsewhen(arithClassValid) {
        // The request is presented this cycle; the wait state is entered once
        // the submodule has accepted it.
        when(arithmetic.io.req_ready) { state:=stateArithWait }
      }
      .elsewhen(operation===8.U||operation===24.U||operation===26.U) { state:=stateCvtPrep }
      .otherwise { computed:=miscNext; state:=statePackIn }
  }.elsewhen(state===stateArithWait) {
    when(arithmetic.io.resp_valid) {
      // The submodule presents its intermediate value in the cycle its
      // producing state is entered.
      computed:=arithmetic.io.resp_result
      state:=statePackIn
    }
  }.elsewhen(state===stateCvtPrep) {
    cvtMagnitudeReg:=cvtPrepMagnitude; cvtScaleReg:=cvtPrepScale
    cvtInvalidReg:=cvtPrepInvalid; cvtSignQReg:=cvtPrepSign
    cvtIntegerMagReg:=0.U; cvtShiftReg:=0.S; cvtGuardReg:=false.B
    cvtStickyReg:=false.B; cvtInexactReg:=false.B
    when(operation===8.U) {
      when(cvtPrepDirect) {
        computed.direct:=true.B
        computed.value:=cvtDirectValue
        computed.flags:=cvtPrepDirectFlags
        computed.sign:=a.sign
        computed.magnitude:=0.U
        computed.scale:=0.S
      }.otherwise {
        computed.direct:=false.B
        computed.value:=0.U
        computed.flags:=0.U
        computed.sign:=cvtPrepSign
        computed.magnitude:=cvtPrepMagnitude
        computed.scale:=cvtPrepScale
      }
      state:=statePackIn
    }.elsewhen(operation===26.U) {
      computed.direct:=false.B
      computed.value:=0.U
      computed.flags:=0.U
      computed.sign:=cvtPrepSign
      computed.magnitude:=cvtPrepMagnitude
      computed.scale:=cvtPrepScale
      state:=statePackIn
    }.otherwise {
      computed.direct:=false.B
      computed.value:=0.U
      computed.flags:=0.U
      computed.sign:=cvtPrepSign
      computed.magnitude:=cvtPrepMagnitude
      computed.scale:=cvtPrepScale
      state:=stateCvtShift
    }
  }.elsewhen(state===stateCvtShift) {
    when(!cvtInvalidReg && !a.zero) {
      when(cvtScaleReg>=256.S) {
        cvtInvalidReg:=true.B
        cvtIntegerMagReg:=0.U
        cvtShiftReg:=0.S
      }.otherwise {
        cvtIntegerMagReg:=cvtShiftedComb
        cvtShiftReg:=cvtShiftComb
      }
    }.otherwise {
      cvtIntegerMagReg:=0.U
      cvtShiftReg:=0.S
    }
    state:=stateCvtGs
  }.elsewhen(state===stateCvtGs) {
    cvtGuardReg:=cvtGuardComb
    cvtStickyReg:=cvtStickyComb
    cvtInexactReg:=cvtGuardComb||cvtStickyComb
    state:=stateCvtRnd
  }.elsewhen(state===stateCvtRnd) {
    cvtIncrementQ:=cvtIncrementComb
    when(cvtIncrementComb) {
      cvtIntegerMagReg:=Cat(cvtIntegerMagReg(255,32),cvtIntegerMagReg(31,0) +% 1.U)
    }
    state:=stateCvtRndHi
  }.elsewhen(state===stateCvtRndHi) {
    when(cvtCarryLo) {
      cvtIntegerMagReg:=Cat(cvtIntegerMagReg(255,32) +% 1.U,cvtIntegerMagReg(31,0))
    }
    state:=stateCvtLimit
  }.elsewhen(state===stateCvtLimit) {
    computed.direct:=true.B
    computed.value:=cvtFinalValue
    computed.flags:=cvtFinalFlags
    computed.sign:=a.sign
    computed.magnitude:=0.U
    computed.scale:=0.S
    state:=statePackIn
  }.elsewhen(state===stateDivPrespec0) {
    when(immediate) {
      divSpecQ:=true.B
      divSpecValueQ:=prepared
      divSpecFlagsQ:=pf
      state:=stateDivPrespec1
    }.otherwise {
      divSpecQ:=false.B
      divSpecValueQ:=0.U
      divSpecFlagsQ:=0.U
      state:=stateDivStart
    }
  }.elsewhen(state===stateDivPrespec1) {
    computed.direct:=divSpecQ
    computed.value:=divSpecValueQ
    computed.flags:=divSpecFlagsQ
    computed.sign:=false.B
    computed.magnitude:=0.U
    computed.scale:=0.S
    state:=statePackIn
  }.elsewhen(state===stateDivStart) {
    when(child.io.req_ready) { state:=stateIterate }
  }.elsewhen(state===stateIterate) {
    when(child.io.resp_valid) {
      computed.direct:=false.B
      computed.value:=0.U
      computed.flags:=0.U
      computed.sign:=child.io.resp_sign
      computed.magnitude:=child.io.resp_magnitude
      computed.scale:=child.io.resp_scale
      state:=statePackIn
    }
  }.elsewhen(state===statePackIn) {
    packDirectReg:=computed.direct
    packValueReg:=computed.value
    packFlagsReg:=computed.flags
    packSignReg:=computed.sign
    packMagnitudeReg:=computed.magnitude
    packScaleReg:=computed.scale
    state:=statePackLod
  }.elsewhen(state===statePackLod) {
    pack0MsbQ:=highestSetBit(packMagnitudeReg)
    state:=statePackExp
  }.elsewhen(state===statePackExp) {
    packExponentReg:=Mux(packMagnitudeReg===0.U,packEmin,pack0ExponentComb)
    state:=statePackS0
  }.elsewhen(state===statePackS0) {
    pack0TargetScaleQ:=pack0TargetScale
    state:=statePackShift
  }.elsewhen(state===statePackShift) {
    val shiftMag=Mux(pack0SignedShift<0.S,(-pack0SignedShift).asUInt,pack0SignedShift.asUInt)
    when(packMagnitudeReg===0.U) {
      packExponentReg:=packEmin
      packShiftRight:=true.B
      packShiftRemaining:=0.U
      packShiftWide:=false.B
      packShiftExact:=false.B
    }.otherwise {
      packShiftRight:=pack0SignedShift>=0.S
      // Shift amounts of 256 or more cannot be produced by the binary stages
      // (the amount has only eight bits); those cases resolve in PACK_S2.
      packShiftRemaining:=Mux(shiftMag>=256.U,0.U(32.W),shiftMag(8,0))
      packShiftWide:=shiftMag>=256.U
      packShiftExact:=shiftMag===256.U
    }
    packShiftedReg:=packMagnitudeReg
    packGuardReg:=false.B
    packStickyQReg:=false.B
    state:=statePackShift1
  }.elsewhen(state===statePackShift1) {
    when(packShiftRemaining(0)) {
      when(packShiftRight) {
        // The SV sticky OR uses the pre-update guard.
        val g=packShiftedReg(0)
        packStickyQReg:=packStickyQReg||packGuardReg
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>1
      }.otherwise {
        packShiftedReg:=packShiftedReg<<1
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,1),0.U(1.W))
    }
    state:=statePackShift2
  }.elsewhen(state===statePackShift2) {
    when(packShiftRemaining(1)) {
      when(packShiftRight) {
        val g=packShiftedReg(1)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(0)
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>2
      }.otherwise {
        packShiftedReg:=packShiftedReg<<2
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,2),0.U(2.W))
    }
    state:=statePackShift4
  }.elsewhen(state===statePackShift4) {
    when(packShiftRemaining(2)) {
      when(packShiftRight) {
        val g=packShiftedReg(3)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(2,0).orR
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>4
      }.otherwise {
        packShiftedReg:=packShiftedReg<<4
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,3),0.U(3.W))
    }
    state:=statePackShift8
  }.elsewhen(state===statePackShift8) {
    when(packShiftRemaining(3)) {
      when(packShiftRight) {
        val g=packShiftedReg(7)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(6,0).orR
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>8
      }.otherwise {
        packShiftedReg:=packShiftedReg<<8
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,4),0.U(4.W))
    }
    state:=statePackShift16
  }.elsewhen(state===statePackShift16) {
    when(packShiftRemaining(4)) {
      when(packShiftRight) {
        val g=packShiftedReg(15)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(14,0).orR
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>16
      }.otherwise {
        packShiftedReg:=packShiftedReg<<16
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,5),0.U(5.W))
    }
    state:=statePackShift32
  }.elsewhen(state===statePackShift32) {
    when(packShiftRemaining(5)) {
      when(packShiftRight) {
        val g=packShiftedReg(31)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(30,0).orR
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>32
      }.otherwise {
        packShiftedReg:=packShiftedReg<<32
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,6),0.U(6.W))
    }
    state:=statePackShift64
  }.elsewhen(state===statePackShift64) {
    when(packShiftRemaining(6)) {
      when(packShiftRight) {
        val g=packShiftedReg(63)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(62,0).orR
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>64
      }.otherwise {
        packShiftedReg:=packShiftedReg<<64
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,7),0.U(7.W))
    }
    state:=statePackShift128
  }.elsewhen(state===statePackShift128) {
    when(packShiftRemaining(7)) {
      when(packShiftRight) {
        val g=packShiftedReg(127)
        packStickyQReg:=packStickyQReg||packGuardReg||packShiftedReg(126,0).orR
        packGuardReg:=g
        packShiftedReg:=packShiftedReg>>128
      }.otherwise {
        packShiftedReg:=packShiftedReg<<128
      }
      packShiftRemaining:=Cat(packShiftRemaining(31,8),0.U(8.W))
    }
    state:=statePackS2
  }.elsewhen(state===statePackS2) {
    // |target_scale - scale| >= 256 leaves nothing but the sticky
    // information, exactly as the single-cycle packer computed it.
    when(packShiftWide) {
      packRoundedReg:=0.U
      when(packShiftRight&&packShiftExact) {
        packGuardReg:=packShiftedReg(255)
        packStickyQReg:=packShiftedReg(254,0).orR
      }.elsewhen(packShiftRight) {
        packGuardReg:=false.B
        packStickyQReg:=packShiftedReg.orR
      }.otherwise {
        packGuardReg:=false.B
        packStickyQReg:=false.B
      }
    }.otherwise {
      packRoundedReg:=packShiftedReg
    }
    state:=statePackS3
  }.elsewhen(state===statePackS3) {
    when(pack3Increment) {
      packRoundedReg:=Cat(packRoundedReg(255,32),packRoundedReg(31,0) +% 1.U)
    }
    packInexactReg:=packGuardReg||packStickyQReg
    packIncrementQ:=pack3Increment
    state:=statePackS3High
  }.elsewhen(state===statePackS3High) {
    when(packIncrementQ && packRoundedReg(31,0)===0.U) {
      packRoundedReg:=Cat(packRoundedReg(255,64) +% 1.U,packRoundedReg(63,32),packRoundedReg(31,0))
    }
    state:=statePackS4
  }.elsewhen(state===statePackS4) {
    packRoundedReg:=pack4Rounded
    packExponentReg:=pack4Exponent
    state:=statePackS5
  }.elsewhen(state===statePackS5) {
    responseFlags:=packedFlags
    responseValue:=packedValue
    state:=stateResponse
  }.elsewhen(state===stateResponse && io.sn_valid) {
    state:=stateIdle
  }
}

object GenerateFPU extends App { ChiselStage.emitSystemVerilogFile(new FPU,args=args,firtoolOpts=Array("-disable-all-randomization","-strip-debug-info")) }
