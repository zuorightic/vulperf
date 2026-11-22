package rv64

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funspec.AnyFunSpec

/** Unit tests exercise the predictor state machine and a complete fetch to
  * writeback path.  The latter intentionally includes an ALU chain and a
  * taken branch (flush); MDU's blocking protocol is exhaustively tested
  * in MDUSpec. */
class BranchPredictorSpec extends AnyFunSpec with ChiselSim {
  describe("BranchPredictor") {
    it("uses pre-update lookup state and trains a two-bit conditional counter") {
      simulate(new BranchPredictor) { dut =>
        def defaults(): Unit = {
          dut.io.update_valid.poke(false.B); dut.io.update_pc.poke(0.U); dut.io.update_target.poke(0.U)
          dut.io.update_actual_next_pc.poke(0.U); dut.io.update_predicted_next_pc.poke(0.U); dut.io.update_predicted_hit.poke(false.B); dut.io.update_conditional.poke(false.B); dut.io.update_taken.poke(false.B)
        }
        defaults(); dut.io.predict_pc.poke(0x100.U); dut.io.predicted_hit.expect(false.B); dut.io.predicted_next_pc.expect(0x104.U)
        // Allocate a conditional taken branch: allocation remains weak NT.
        dut.io.update_valid.poke(true.B); dut.io.update_pc.poke(0x100.U); dut.io.update_target.poke(0x140.U); dut.io.update_actual_next_pc.poke(0x140.U); dut.io.update_predicted_next_pc.poke(0x104.U); dut.io.update_conditional.poke(true.B); dut.io.update_taken.poke(true.B); dut.clock.step()
        defaults(); dut.io.predicted_hit.expect(true.B); dut.io.predicted_taken.expect(false.B)
        // A second taken outcome promotes 01 -> 10 and redirects lookup.
        dut.io.update_valid.poke(true.B); dut.io.update_pc.poke(0x100.U); dut.io.update_target.poke(0x140.U); dut.io.update_actual_next_pc.poke(0x140.U); dut.io.update_predicted_next_pc.poke(0x104.U); dut.io.update_predicted_hit.poke(true.B); dut.io.update_conditional.poke(true.B); dut.io.update_taken.poke(true.B); dut.clock.step()
        defaults(); dut.io.predicted_taken.expect(true.B); dut.io.predicted_next_pc.expect(0x140.U); dut.io.prediction_count.expect(2.U); dut.io.misprediction_count.expect(2.U); dut.io.btb_hit_count.expect(1.U)
      }
    }
  }
}

class CoreSpec extends AnyFunSpec with ChiselSim {
  private def i(op: Int, rd: Int, f3: Int, rs1: Int, imm: Int): BigInt = ((imm & 0xfff).toLong << 20) | (rs1.toLong << 15) | (f3.toLong << 12) | (rd.toLong << 7) | op
  private def r(rd:Int, f3:Int, rs1:Int, rs2:Int, f7:Int=0): BigInt = (f7.toLong<<25)|(rs2.toLong<<20)|(rs1.toLong<<15)|(f3.toLong<<12)|(rd.toLong<<7)|0x33
  private def b(rs1:Int,rs2:Int,f3:Int,imm:Int):BigInt = { val x=imm & 0x1fff; (((x>>12)&1L)<<31)|(((x>>5)&0x3fL)<<25)|(rs2.toLong<<20)|(rs1.toLong<<15)|(f3.toLong<<12)|(((x>>1)&15L)<<8)|(((x>>11)&1L)<<7)|0x63 }
  describe("Core") {
    it("moves instructions through real pipeline registers and flushes a branch") {
      simulate(new Core) { dut =>
        val prog=Map[BigInt,BigInt](
          BigInt(0) -> i(0x13,1,0,0,7), BigInt(4) -> i(0x13,2,0,0,9), BigInt(8) -> i(0x13,3,0,1,9), // ADDI x3,x1,9
          BigInt(12) -> i(0x13,0,0,0,0), BigInt(16) -> b(3,0,1,8), BigInt(20) -> i(0x13,4,0,0,99), BigInt(24) -> i(0x13,5,0,0,1))
        dut.io.dmem_ready.poke(true.B); dut.io.dmem_rdata.poke(0.U)
        for (_ <- 0 until 70) {
          val address=dut.io.ifetch_addr.peek().litValue
          dut.io.ifetch_inst.poke(prog.getOrElse(address, BigInt(0x13)).U)
          dut.clock.step()
        }
        dut.io.registers(1).expect(7.U); dut.io.registers(2).expect(9.U); dut.io.registers(3).expect(16.U)
        // The taken BNE must squash addi x4,99 and retire the target addi.
        dut.io.registers(4).expect(0.U); dut.io.registers(5).expect(1.U)
        assert(dut.io.instret_count.peek().litValue >= 5, "program instructions must reach writeback")
      }
    }
  }
}
