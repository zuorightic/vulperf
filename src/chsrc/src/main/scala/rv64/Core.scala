package rv64

import chisel3._
import chisel3.util._
import _root_.circt.stage.ChiselStage

class CoreIO extends Bundle {
  val ifetch_valid = Output(Bool()); val ifetch_addr = Output(UInt(64.W)); val ifetch_inst = Input(UInt(32.W))
  val dmem_valid = Output(Bool()); val dmem_write = Output(Bool()); val dmem_addr = Output(UInt(64.W)); val dmem_wdata = Output(UInt(64.W)); val dmem_wmask = Output(UInt(8.W)); val dmem_ready = Input(Bool()); val dmem_rdata = Input(UInt(64.W))
  val cycle_count = Output(UInt(64.W)); val instret_count = Output(UInt(64.W)); val next_fetch_pc = Output(UInt(64.W))
  val registers = Output(Vec(32, UInt(64.W))); val float_registers = Output(Vec(32, UInt(64.W)))
  val fflags = Output(UInt(5.W)); val frm = Output(UInt(3.W)); val pipeline_valid = Output(UInt(4.W))
  val muldiv_busy = Output(Bool()); val fpu_busy = Output(Bool()); val muldiv_remaining = Output(UInt(6.W))
  val error_pending = Output(Bool()); val error_code = Output(UInt(3.W)); val error_pc = Output(UInt(64.W)); val error_value = Output(UInt(64.W)); val error_inst = Output(UInt(32.W))
  val prediction_count = Output(UInt(64.W)); val misprediction_count = Output(UInt(64.W)); val btb_hit_count = Output(UInt(64.W))
}

// Cycle-for-cycle transcription of svsrc/core/Core.sv.  Stage payload layout,
// decode/execute functions, forwarding rules, stall/flush decisions and the
// WB->MEM->EX->ID->IF next-state ordering all mirror the reference RTL.
class Decoded extends Bundle {
  val legal=Bool(); val writesRd=Bool(); val writesFrd=Bool(); val useRs1=Bool(); val useRs2=Bool()
  val useFrs1=Bool(); val useFrs2=Bool(); val useFrs3=Bool(); val useImm=Bool(); val wordOp=Bool()
  val isLui=Bool(); val isAuipc=Bool(); val isJal=Bool(); val isJalr=Bool(); val isBranch=Bool()
  val isLoad=Bool(); val isStore=Bool()
  val isFence=Bool(); val isMuldiv=Bool(); val isFpu=Bool(); val isFloatMem=Bool(); val isFpCsr=Bool()
  val rd=UInt(5.W); val rs1=UInt(5.W); val rs2=UInt(5.W); val frs3=UInt(5.W)
  val aluOp=UInt(4.W); val muldivOp=UInt(4.W); val memWidth=UInt(4.W)
  val branchOp=UInt(3.W)
  val memUnsigned=Bool()
  val inst=UInt(32.W)
  val imm=UInt(64.W)
}
class IfIdT extends Bundle {
  val valid=Bool(); val predictionHit=Bool()
  val pc=UInt(64.W); val predictedNextPc=UInt(64.W); val inst=UInt(32.W)
}
class IdExT extends Bundle {
  val valid=Bool(); val predictionHit=Bool()
  val pc=UInt(64.W); val predictedNextPc=UInt(64.W); val rs1Value=UInt(64.W); val rs2Value=UInt(64.W)
  val frs1Value=UInt(64.W); val frs2Value=UInt(64.W); val frs3Value=UInt(64.W)
  val dec=new Decoded
}
// WB uses the same payload layout; memory fields are ignored there, as in SV.
class ResultT extends Bundle {
  val valid=Bool(); val writesRd=Bool(); val writesFrd=Bool(); val isLoad=Bool(); val isStore=Bool(); val isFloatMem=Bool()
  val memUnsigned=Bool(); val writesFflags=Bool(); val writesFrm=Bool(); val error=Bool()
  val pc=UInt(64.W); val result=UInt(64.W); val memAddr=UInt(64.W); val storeData=UInt(64.W); val errorValue=UInt(64.W)
  val inst=UInt(32.W)
  val rd=UInt(5.W); val fflags=UInt(5.W); val newFflags=UInt(5.W)
  val newFrm=UInt(3.W); val errorCode=UInt(3.W)
  val memWidth=UInt(4.W)
}

class Core(resetPc: BigInt = 0) extends Module {
  val io=IO(new CoreIO)
  val fetchPc=RegInit(resetPc.U(64.W))
  val ifId=RegInit(0.U.asTypeOf(new IfIdT)); val idEx=RegInit(0.U.asTypeOf(new IdExT))
  val exMem=RegInit(0.U.asTypeOf(new ResultT)); val memWb=RegInit(0.U.asTypeOf(new ResultT))
  val registers=RegInit(VecInit(Seq.fill(32)(0.U(64.W)))); val floatRegisters=RegInit(VecInit(Seq.fill(32)(0.U(64.W))))
  val cycleCount=RegInit(0.U(64.W)); val instretCount=RegInit(0.U(64.W))
  val fflags=RegInit(0.U(5.W)); val frm=RegInit(0.U(3.W))

  // ALU localparams: ADD=0 SUB=1 SLL=2 SLT=3 SLTU=4 XOR=5 SRL=6 SRA=7 OR=8 AND=9
  private def sx(x: UInt, n: Int): UInt = Cat(Fill(64-n, x(n-1)), x)

  def decode(ins: UInt): Decoded = {
    val t=WireDefault(0.U.asTypeOf(new Decoded))
    val op=ins(6,0); val f3=ins(14,12); val f7=ins(31,25); val fpOp=ins(31,27)
    val validRm=f3 <= 4.U || f3 === 7.U
    t.legal := true.B; t.inst := ins; t.memWidth := 8.U
    t.rd := ins(11,7); t.rs1 := ins(19,15); t.rs2 := ins(24,20); t.frs3 := ins(31,27)
    t.imm := sx(ins(31,20), 12)
    when(op === 0x37.U || op === 0x17.U) {
      t.isLui := op === 0x37.U; t.isAuipc := op === 0x17.U; t.writesRd := true.B
      t.imm := Cat(Fill(32, ins(31)), ins(31,12), 0.U(12.W))
    }.elsewhen(op === 0x6f.U) {
      t.isJal := true.B; t.writesRd := true.B
      t.imm := sx(Cat(ins(31), ins(19,12), ins(20), ins(30,21), 0.U(1.W)), 21)
    }.elsewhen(op === 0x67.U) {
      t.isJalr := true.B; t.writesRd := true.B; t.useRs1 := true.B; t.legal := f3 === 0.U
    }.elsewhen(op === 0x63.U) {
      t.isBranch := true.B; t.useRs1 := true.B; t.useRs2 := true.B; t.branchOp := f3
      t.imm := sx(Cat(ins(31), ins(7), ins(30,25), ins(11,8), 0.U(1.W)), 13)
      t.legal := f3 === 0.U || f3 === 1.U || f3 >= 4.U
    }.elsewhen(op === 0x03.U || op === 0x07.U || op === 0x23.U || op === 0x27.U) {
      t.isStore := op === 0x23.U || op === 0x27.U; t.isLoad := !t.isStore
      t.isFloatMem := op === 0x07.U || op === 0x27.U
      t.useRs1 := true.B; t.useRs2 := t.isStore && !t.isFloatMem
      t.useFrs2 := t.isStore && t.isFloatMem
      t.writesRd := t.isLoad && !t.isFloatMem
      t.writesFrd := t.isLoad && t.isFloatMem
      when(t.isStore) { t.imm := sx(Cat(ins(31,25), ins(11,7)), 12) }
      t.memWidth := (1.U(4.W) << f3(1,0))(3,0); t.memUnsigned := f3(2)
      when(t.isFloatMem) { t.legal := f3 === 2.U || f3 === 3.U }
      .elsewhen(t.isStore) { t.legal := f3 <= 3.U }
      .otherwise { t.legal := f3 <= 6.U }
    }.elsewhen(op === 0x43.U || op === 0x47.U || op === 0x4b.U || op === 0x4f.U) {
      t.isFpu := true.B; t.writesFrd := true.B; t.useFrs1 := true.B; t.useFrs2 := true.B; t.useFrs3 := true.B
      t.legal := ins(26,25) <= 1.U && validRm
    }.elsewhen(op === 0x53.U) {
      t.isFpu := true.B; t.legal := ins(26,25) <= 1.U
      when(fpOp === 0.U || fpOp === 1.U || fpOp === 2.U || fpOp === 3.U) {
        t.writesFrd := true.B; t.useFrs1 := true.B; t.useFrs2 := true.B; t.legal := ins(26,25) <= 1.U && validRm
      }.elsewhen(fpOp === 11.U) {
        t.writesFrd := true.B; t.useFrs1 := true.B; t.legal := ins(26,25) <= 1.U && t.rs2 === 0.U && validRm
      }.elsewhen(fpOp === 4.U || fpOp === 5.U) {
        t.writesFrd := true.B; t.useFrs1 := true.B; t.useFrs2 := true.B
        t.legal := ins(26,25) <= 1.U && Mux(fpOp === 4.U, f3 <= 2.U, f3 <= 1.U)
      }.elsewhen(fpOp === 8.U) {
        t.writesFrd := true.B; t.useFrs1 := true.B
        t.legal := ins(26,25) <= 1.U && validRm && ((f7 === 0x20.U && t.rs2 === 1.U) || (f7 === 0x21.U && t.rs2 === 0.U))
      }.elsewhen(fpOp === 20.U) {
        t.writesRd := true.B; t.useFrs1 := true.B; t.useFrs2 := true.B; t.legal := ins(26,25) <= 1.U && f3 <= 2.U
      }.elsewhen(fpOp === 24.U) {
        t.writesRd := true.B; t.useFrs1 := true.B; t.legal := ins(26,25) <= 1.U && t.rs2 <= 3.U && validRm
      }.elsewhen(fpOp === 26.U) {
        t.writesFrd := true.B; t.useRs1 := true.B; t.legal := ins(26,25) <= 1.U && t.rs2 <= 3.U && validRm
      }.elsewhen(fpOp === 28.U) {
        t.writesRd := true.B; t.useFrs1 := true.B; t.legal := ins(26,25) <= 1.U && t.rs2 === 0.U && f3 <= 1.U
      }.elsewhen(fpOp === 30.U) {
        t.writesFrd := true.B; t.useRs1 := true.B; t.legal := ins(26,25) <= 1.U && t.rs2 === 0.U && f3 === 0.U
      }.otherwise { t.legal := false.B }
    }.elsewhen(op === 0x13.U || op === 0x1b.U || op === 0x33.U || op === 0x3b.U) {
      t.writesRd := true.B; t.useRs1 := true.B; t.useImm := !op(5); t.useRs2 := op(5); t.wordOp := op(3)
      when(f3 === 0.U) { t.aluOp := 0.U }.elsewhen(f3 === 1.U) { t.aluOp := 2.U }.elsewhen(f3 === 2.U) { t.aluOp := 3.U }
      .elsewhen(f3 === 3.U) { t.aluOp := 4.U }.elsewhen(f3 === 4.U) { t.aluOp := 5.U }.elsewhen(f3 === 5.U) { t.aluOp := 6.U }
      .elsewhen(f3 === 6.U) { t.aluOp := 8.U }.elsewhen(f3 === 7.U) { t.aluOp := 9.U }
      when(t.wordOp && !(f3 === 0.U || f3 === 1.U || f3 === 5.U)) { t.legal := false.B }
      when(t.useImm) {
        when(f3 === 1.U || f3 === 5.U) {
          t.imm := Mux(t.wordOp, Cat(0.U(59.W), ins(24,20)), Cat(0.U(58.W), ins(25,20)))
          when(f3 === 1.U) {
            t.legal := Mux(t.wordOp, f7 === 0.U, ins(31,26) === 0.U)
          }.otherwise {
            t.aluOp := Mux(ins(30), 7.U, 6.U)
            t.legal := Mux(t.wordOp, f7 === 0.U || f7 === 0x20.U, ins(31,26) === 0.U || ins(31,26) === 0x10.U)
          }
        }
      }.elsewhen(f7 === 1.U) {
        t.isMuldiv := true.B; t.muldivOp := (Cat(0.U(1.W), f3) + 1.U)(3,0)
        t.legal := !t.wordOp || f3 === 0.U || f3 >= 4.U
      }.elsewhen(f7 === 0x20.U) {
        t.legal := f3 === 0.U || f3 === 5.U; t.aluOp := Mux(f3 === 0.U, 1.U, 7.U)
      }.elsewhen(f7 =/= 0.U) { t.legal := false.B }
    }.elsewhen(op === 0x73.U) {
      t.isFpCsr := true.B; t.writesRd := true.B; t.useRs1 := f3 >= 1.U && f3 <= 3.U
      t.legal := f3 =/= 0.U && f3 =/= 4.U && ins(31,20) >= 1.U && ins(31,20) <= 3.U
    }.elsewhen(op === 0x0f.U) {
      t.isFence := true.B; t.legal := f3 === 0.U && t.rd === 0.U && t.rs1 === 0.U
    }
    // The SV decoder clears write/use flags after legality is final; mirror it
    // on a second wire so legality never depends on the cleared fields.
    val d=Wire(new Decoded); d := t
    when(!t.legal) {
      d.writesRd := false.B; d.writesFrd := false.B; d.useRs1 := false.B; d.useRs2 := false.B
      d.useFrs1 := false.B; d.useFrs2 := false.B; d.useFrs3 := false.B
      d.isLoad := false.B; d.isStore := false.B; d.isMuldiv := false.B; d.isFpu := false.B
      d.isFloatMem := false.B; d.isFpCsr := false.B
    }
    d
  }

  def alu(d: Decoded, a: UInt, b: UInt): UInt = {
    val sh=Mux(d.wordOp, Cat(0.U(1.W), b(4,0)), b(5,0))
    val r=WireDefault(0.U(64.W))
    switch(d.aluOp) {
      is(0.U) { r := a + b }
      is(1.U) { r := a - b }
      is(2.U) { r := (a << sh)(63, 0) }
      is(3.U) { r := Mux(a.asSInt < b.asSInt, 1.U(64.W), 0.U(64.W)) }
      is(4.U) { r := Mux(a < b, 1.U(64.W), 0.U(64.W)) }
      is(5.U) { r := a ^ b }
      is(6.U) { r := Mux(d.wordOp, Cat(0.U(32.W), a(31,0)) >> sh, a >> sh) }
      is(7.U) { r := Mux(d.wordOp, (a(31,0).asSInt >> sh).asUInt, (a.asSInt >> sh).asUInt) }
      is(8.U) { r := a | b }
      is(9.U) { r := a & b }
    }
    Mux(d.wordOp, Cat(Fill(32, r(31)), r(31,0)), r)
  }

  def execute(id: IdExT, a: UInt, b: UInt): ResultT = {
    val e=WireDefault(0.U.asTypeOf(new ResultT))
    e.valid := id.valid; e.pc := id.pc; e.inst := id.dec.inst
    e.writesRd := id.dec.writesRd; e.writesFrd := id.dec.writesFrd; e.rd := id.dec.rd
    e.isLoad := id.dec.isLoad; e.isStore := id.dec.isStore; e.isFloatMem := id.dec.isFloatMem
    e.memWidth := id.dec.memWidth; e.memUnsigned := id.dec.memUnsigned
    e.memAddr := a + id.dec.imm; e.storeData := b
    when(!id.dec.legal) {
      e.error := true.B; e.errorCode := 1.U; e.errorValue := Cat(0.U(32.W), id.dec.inst)
    }.elsewhen(id.dec.isLui) { e.result := id.dec.imm }
    .elsewhen(id.dec.isAuipc) { e.result := id.pc + id.dec.imm }
    .elsewhen(id.dec.isJal || id.dec.isJalr) { e.result := id.pc + 4.U }
    .elsewhen(id.dec.isLoad || id.dec.isStore) {
      when((e.memAddr & (Cat(0.U(60.W), e.memWidth) - 1.U)) =/= 0.U) {
        e.error := true.B; e.errorCode := Mux(id.dec.isLoad, 3.U, 4.U); e.errorValue := e.memAddr
      }
    }.elsewhen(!id.dec.isBranch && !id.dec.isFence) {
      e.result := alu(id.dec, a, Mux(id.dec.useImm, id.dec.imm, b))
    }
    when(e.error) { e.writesRd := false.B; e.writesFrd := false.B }
    e
  }

  def forwardValue(original: UInt, used: Bool, floating: Bool, rs: UInt, ex: ResultT, wb: ResultT): UInt =
    Mux(!used || (!floating && rs === 0.U), 0.U,
      Mux(ex.valid && !ex.error && !ex.isLoad && ex.rd === rs && Mux(floating, ex.writesFrd, ex.writesRd), ex.result,
        Mux(wb.valid && !wb.error && wb.rd === rs && Mux(floating, wb.writesFrd, wb.writesRd), wb.result, original)))

  // Branch predictor, MDU and FPU instantiate exactly as the SV port map.
  val bp=Module(new BranchPredictor); val mdu=Module(new MDU); val fpu=Module(new FPU)
  // Forwarded CSR view: WB contributes first, then EX, as in the reference.
  val wbFflags=Mux(memWb.valid && !memWb.error,
    Mux(memWb.writesFflags, memWb.newFflags, fflags | memWb.fflags), fflags)
  val forwardedFflags=Mux(exMem.valid && !exMem.error,
    Mux(exMem.writesFflags, exMem.newFflags, wbFflags | exMem.fflags), wbFflags)
  val wbFrm=Mux(memWb.valid && !memWb.error && memWb.writesFrm, memWb.newFrm, frm)
  val forwardedFrm=Mux(exMem.valid && !exMem.error && exMem.writesFrm, exMem.newFrm, wbFrm)
  val predictedPc=bp.io.predicted_next_pc; val predictedHit=bp.io.predicted_hit
  bp.io.predict_pc := fetchPc
  val lhs=forwardValue(idEx.rs1Value, idEx.dec.useRs1, false.B, idEx.dec.rs1, exMem, memWb)
  val rhs=forwardValue(idEx.rs2Value, idEx.dec.useRs2, false.B, idEx.dec.rs2, exMem, memWb)
  val frs1=forwardValue(idEx.frs1Value, idEx.dec.useFrs1, true.B, idEx.dec.rs1, exMem, memWb)
  val frs2=forwardValue(idEx.frs2Value, idEx.dec.useFrs2, true.B, idEx.dec.rs2, exMem, memWb)
  val frs3=forwardValue(idEx.frs3Value, idEx.dec.useFrs3, true.B, idEx.dec.frs3, exMem, memWb)
  mdu.io.s1_valid := false.B; mdu.io.s1_op := idEx.dec.muldivOp; mdu.io.s1_word := idEx.dec.wordOp
  mdu.io.s1_lhs := lhs; mdu.io.s1_rhs := rhs; mdu.io.sn_valid := false.B
  fpu.io.s1_valid := false.B; fpu.io.s1_inst := idEx.dec.inst
  fpu.io.s1_rs1 := Mux(idEx.dec.useFrs1, frs1, lhs); fpu.io.s1_rs2 := frs2; fpu.io.s1_rs3 := frs3
  fpu.io.s1_frm := Cat(0.U(5.W), forwardedFrm); fpu.io.sn_valid := false.B
  bp.io.update_valid := false.B; bp.io.update_pc := idEx.pc; bp.io.update_target := fetchPc
  bp.io.update_actual_next_pc := fetchPc; bp.io.update_predicted_next_pc := idEx.predictedNextPc
  bp.io.update_predicted_hit := idEx.predictionHit; bp.io.update_conditional := idEx.dec.isBranch
  bp.io.update_taken := false.B

  // Data-memory interface: aligned 64-bit transfer with byte write enables.
  io.dmem_valid := exMem.valid && !exMem.error && (exMem.isLoad || exMem.isStore)
  io.dmem_addr := Cat(exMem.memAddr(63,3), 0.U(3.W)); io.dmem_write := exMem.isStore
  io.dmem_wdata := (exMem.storeData << (exMem.memAddr(2,0) << 3))(63,0)
  val baseMask=Mux(exMem.memWidth === 8.U, 0xff.U(8.W), ((1.U(8.W) << exMem.memWidth(2,0)) - 1.U)(7,0))
  io.dmem_wmask := Mux(exMem.isStore, (baseMask << exMem.memAddr(2,0))(7,0), 0.U)
  val laneData=io.dmem_rdata >> (exMem.memAddr(2,0) << 3)
  val memoryStall=io.dmem_valid && !io.dmem_ready

  val nextPc=WireDefault(fetchPc)
  val nextIf=WireDefault(ifId); val nextIdExStage=WireDefault(idEx)
  val nextEx=WireDefault(0.U.asTypeOf(new ResultT)); val nextWb=WireDefault(0.U.asTypeOf(new ResultT))

  when(exMem.valid) {
    when(memoryStall) { nextEx := exMem }
    .otherwise {
      nextWb := exMem
      when(io.dmem_valid && exMem.isLoad) {
        when(exMem.isFloatMem) {
          nextWb.result := Mux(exMem.memWidth === 4.U, Cat(0xffffffffL.U(32.W), laneData(31,0)), laneData)
        }.otherwise {
          nextWb.result := MuxLookup(exMem.memWidth, laneData)(Seq(
            1.U -> Cat(Fill(56, !exMem.memUnsigned && laneData(7)), laneData(7,0)),
            2.U -> Cat(Fill(48, !exMem.memUnsigned && laneData(15)), laneData(15,0)),
            4.U -> Cat(Fill(32, !exMem.memUnsigned && laneData(31)), laneData(31,0))))
        }
      }
    }
  }

  val redirect=WireDefault(false.B); val branchUpdate=WireDefault(false.B); val branchTaken=WireDefault(false.B)
  val branchTarget=WireDefault(fetchPc); val actualPc=WireDefault(fetchPc)
  val mduIn=WireDefault(false.B); val mduOut=WireDefault(false.B)
  val fpuIn=WireDefault(false.B); val fpuOut=WireDefault(false.B)

  mdu.io.s1_valid := mduIn; mdu.io.sn_valid := mduOut
  fpu.io.s1_valid := fpuIn; fpu.io.sn_valid := fpuOut
  bp.io.update_valid := branchUpdate; bp.io.update_target := branchTarget
  bp.io.update_actual_next_pc := actualPc; bp.io.update_taken := branchTaken

  when(!memoryStall && idEx.valid) {
    when(idEx.dec.isMuldiv && idEx.dec.legal) {
      mduOut := mdu.io.busy; mduIn := !mdu.io.busy
      when(mdu.io.busy && mdu.io.sn_ready) {
        nextEx := execute(idEx, lhs, rhs); nextEx.result := mdu.io.sn_result
        nextIdExStage := 0.U.asTypeOf(new IdExT)
      }
    }.elsewhen(idEx.dec.isFpu && idEx.dec.legal) {
      fpuOut := fpu.io.busy
      when(fpu.io.busy && fpu.io.sn_ready) {
        nextEx := execute(idEx, lhs, rhs); nextEx.result := fpu.io.sn_result; nextEx.fflags := fpu.io.sn_fflags
        nextIdExStage := 0.U.asTypeOf(new IdExT)
      }.elsewhen(!fpu.io.busy) {
        when(idEx.dec.inst(14,12) === 7.U && forwardedFrm > 4.U) {
          nextEx := execute(idEx, lhs, rhs); nextEx.error := true.B; nextEx.errorCode := 1.U
          nextEx.errorValue := Cat(0.U(32.W), idEx.dec.inst)
          nextEx.writesRd := false.B; nextEx.writesFrd := false.B
          nextIdExStage := 0.U.asTypeOf(new IdExT)
        }.otherwise { fpuIn := true.B }
      }
    }.otherwise {
      nextEx := execute(idEx, lhs, Mux(idEx.dec.useFrs2, frs2, rhs))
      nextIdExStage := 0.U.asTypeOf(new IdExT)
      when(idEx.dec.legal && idEx.dec.isFpCsr) {
        val csrAddr=idEx.dec.inst(31,20)
        val csrOld=MuxLookup(csrAddr, Cat(0.U(56.W), forwardedFrm, forwardedFflags))(
          Seq(1.U -> Cat(0.U(59.W), forwardedFflags), 2.U -> Cat(0.U(61.W), forwardedFrm)))
        val csrSource=Mux(idEx.dec.inst(14), Cat(0.U(59.W), idEx.dec.rs1), lhs)
        val csrWrite=idEx.dec.inst(13,12) === 1.U || csrSource =/= 0.U
        val csrNew=MuxLookup(idEx.dec.inst(13,12), csrSource)(
          Seq(2.U -> (csrOld | csrSource), 3.U -> (csrOld & ~csrSource)))
        nextEx.result := csrOld
        when(csrWrite && csrAddr =/= 2.U) { nextEx.writesFflags := true.B; nextEx.newFflags := csrNew(4,0) }
        when(csrWrite && csrAddr =/= 1.U) {
          nextEx.writesFrm := true.B
          nextEx.newFrm := Mux(csrAddr === 3.U, csrNew(7,5), csrNew(2,0))
        }
      }
      when(idEx.dec.legal && (idEx.dec.isJal || idEx.dec.isJalr || idEx.dec.isBranch)) {
        branchTaken := idEx.dec.isJal || idEx.dec.isJalr
        when(idEx.dec.isBranch) {
          branchTaken := MuxLookup(idEx.dec.branchOp, false.B)(Seq(
            0.U -> (lhs === rhs), 1.U -> (lhs =/= rhs),
            4.U -> (lhs.asSInt < rhs.asSInt), 5.U -> (lhs.asSInt >= rhs.asSInt),
            6.U -> (lhs < rhs), 7.U -> (lhs >= rhs)))
        }
        branchTarget := Mux(idEx.dec.isJalr, (lhs + idEx.dec.imm) & ~1.U(64.W), idEx.pc + idEx.dec.imm)
        when(branchTaken && branchTarget(1,0) =/= 0.U) {
          nextEx.error := true.B; nextEx.writesRd := false.B
          nextEx.errorCode := 2.U; nextEx.errorValue := branchTarget
        }.otherwise {
          actualPc := Mux(branchTaken, branchTarget, idEx.pc + 4.U)
          branchUpdate := true.B; redirect := actualPc =/= idEx.predictedNextPc
        }
      }
    }
  }

  val decoded=decode(ifId.inst)
  val loadHazard=idEx.valid && idEx.dec.legal && idEx.dec.isLoad &&
    ((idEx.dec.writesRd && idEx.dec.rd =/= 0.U &&
      ((decoded.useRs1 && decoded.rs1 === idEx.dec.rd) || (decoded.useRs2 && decoded.rs2 === idEx.dec.rd))) ||
     (idEx.dec.writesFrd &&
      ((decoded.useFrs1 && decoded.rs1 === idEx.dec.rd) || (decoded.useFrs2 && decoded.rs2 === idEx.dec.rd) ||
       (decoded.useFrs3 && decoded.frs3 === idEx.dec.rd))))

  // SV reads next_id.valid procedurally before the move; stage the wire so the
  // move condition (and ifetch_valid) never read the final nextId network.
  val moveTaken=(!nextIdExStage.valid && ifId.valid && !loadHazard)
  val nextId=WireDefault(nextIdExStage)
  when(memoryStall) {
    nextIf := ifId; nextId := nextIdExStage; nextPc := fetchPc
    // WB retires from the current mem_wb before it is cleared next cycle;
    // refresh the retained operands with this cycle's forwarded values.
    nextId.rs1Value := lhs; nextId.rs2Value := rhs
    nextId.frs1Value := frs1; nextId.frs2Value := frs2; nextId.frs3Value := frs3
  }.elsewhen(redirect) {
    nextIf := 0.U.asTypeOf(new IfIdT); nextId := 0.U.asTypeOf(new IdExT); nextPc := actualPc
  }.elsewhen(moveTaken) {
    nextId := 0.U.asTypeOf(new IdExT)
    nextId.valid := true.B; nextId.pc := ifId.pc
    nextId.predictedNextPc := ifId.predictedNextPc; nextId.predictionHit := ifId.predictionHit
    nextId.dec := decoded
    nextId.rs1Value := Mux(decoded.rs1 === 0.U, 0.U, registers(decoded.rs1))
    nextId.rs2Value := Mux(decoded.rs2 === 0.U, 0.U, registers(decoded.rs2))
    nextId.frs1Value := floatRegisters(decoded.rs1); nextId.frs2Value := floatRegisters(decoded.rs2)
    nextId.frs3Value := floatRegisters(decoded.frs3)
    when(memWb.valid && !memWb.error) {
      when(memWb.writesRd && memWb.rd =/= 0.U) {
        when(decoded.useRs1 && decoded.rs1 === memWb.rd) { nextId.rs1Value := memWb.result }
        when(decoded.useRs2 && decoded.rs2 === memWb.rd) { nextId.rs2Value := memWb.result }
      }
      when(memWb.writesFrd) {
        when(decoded.useFrs1 && decoded.rs1 === memWb.rd) { nextId.frs1Value := memWb.result }
        when(decoded.useFrs2 && decoded.rs2 === memWb.rd) { nextId.frs2Value := memWb.result }
        when(decoded.useFrs3 && decoded.frs3 === memWb.rd) { nextId.frs3Value := memWb.result }
      }
    }
    nextIf := 0.U.asTypeOf(new IfIdT)
  }

  // SV assigns ifetch_valid after the ID/EX move clears next_if; expressed
  // via moveTaken so the network stays acyclic.
  val ifetchValid=(!memoryStall && !redirect && (!ifId.valid || moveTaken))
  when(ifetchValid) {
    nextIf.valid := true.B; nextIf.pc := fetchPc
    nextIf.predictedNextPc := predictedPc; nextIf.predictionHit := predictedHit
    nextIf.inst := io.ifetch_inst; nextPc := predictedPc
  }

  io.ifetch_valid := ifetchValid; io.ifetch_addr := fetchPc; io.next_fetch_pc := fetchPc

  cycleCount := cycleCount + 1.U; fetchPc := nextPc
  ifId := nextIf; idEx := nextId; exMem := nextEx; memWb := nextWb
  when(memWb.valid && !memWb.error) {
    instretCount := instretCount + 1.U
    when(memWb.writesRd && memWb.rd =/= 0.U) { registers(memWb.rd) := memWb.result }
    when(memWb.writesFrd) { floatRegisters(memWb.rd) := memWb.result }
    fflags := Mux(memWb.writesFflags, memWb.newFflags, fflags | memWb.fflags)
    when(memWb.writesFrm) { frm := memWb.newFrm }
  }

  io.cycle_count := cycleCount; io.instret_count := instretCount
  io.registers := registers; io.float_registers := floatRegisters
  io.fflags := fflags; io.frm := frm
  io.pipeline_valid := Cat(memWb.valid, exMem.valid, idEx.valid, ifId.valid)
  io.muldiv_busy := mdu.io.busy; io.fpu_busy := fpu.io.busy; io.muldiv_remaining := mdu.io.remaining
  io.error_pending := memWb.valid && memWb.error
  io.error_code := memWb.errorCode; io.error_pc := memWb.pc
  io.error_value := memWb.errorValue; io.error_inst := memWb.inst
  io.prediction_count := bp.io.prediction_count
  io.misprediction_count := bp.io.misprediction_count
  io.btb_hit_count := bp.io.btb_hit_count
}
object GenerateCore extends App { ChiselStage.emitSystemVerilogFile(new Core, args=args, firtoolOpts=Array("-disable-all-randomization","-strip-debug-info")) }
