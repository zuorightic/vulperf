package rv64

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funspec.AnyFunSpec

/** Directed cycle-level test for the pipelined FPU, its arithmetic child and the 64-step divider. */
class FPUSpec extends AnyFunSpec with ChiselSim {
  private def fp(op: Int, rm: Int = 0, rs2: Int = 0, d: Boolean = true): BigInt =
    (BigInt(op) << 27) | (if (d) BigInt(1) << 25 else 0) | (BigInt(rs2) << 20) | (BigInt(rm) << 12) | 0x53
  private val one = BigInt("3ff0000000000000",16)
  private val two = BigInt("4000000000000000",16)

  describe("FPU") {
    it("has a pipelined arithmetic/conversion/pack path, a 64-step DivSqrt child, and blocking response handshakes") {
      simulate(new FPU) { dut =>
        def run(inst: BigInt, a: BigInt, b: BigInt, c: BigInt, expected: BigInt,
                flags: Int = 0, latency: Int = 3, frm: Int = 0): Unit = {
          dut.io.s1_valid.poke(true.B); dut.io.s1_inst.poke(inst.U); dut.io.s1_rs1.poke(a.U); dut.io.s1_rs2.poke(b.U); dut.io.s1_rs3.poke(c.U); dut.io.s1_frm.poke(frm.U); dut.io.sn_valid.poke(false.B)
          dut.io.s1_ready.expect(true.B); dut.clock.step(); dut.io.s1_valid.poke(false.B)
          for (_ <- 1 until latency) { dut.io.busy.expect(true.B); dut.io.s1_ready.expect(false.B); dut.io.sn_ready.expect(false.B); dut.clock.step() }
          dut.io.sn_ready.expect(true.B); dut.io.sn_result.expect(expected.U); dut.io.sn_fflags.expect(flags.U)
          // A held result remains stable and cannot be overwritten by input.
          dut.io.s1_valid.poke(true.B); dut.io.s1_inst.poke(fp(2).U); dut.io.s1_rs1.poke(one.U); dut.io.s1_rs2.poke(two.U)
          for (_ <- 0 until 2) { dut.io.sn_valid.poke(false.B); dut.io.s1_ready.expect(false.B); dut.io.sn_result.expect(expected.U); dut.clock.step() }
          dut.io.sn_valid.poke(true.B); dut.clock.step(); dut.io.sn_valid.poke(false.B); dut.io.s1_valid.poke(false.B)
          dut.io.busy.expect(false.B); dut.io.s1_ready.expect(true.B)
        }

        run(fp(0),one,two,0,BigInt("4008000000000000",16),latency=31)
        run(fp(1),two,one,0,one,latency=31)
        run(fp(1,2),one,one,0,BigInt("8000000000000000",16),latency=31)
        run(fp(2),two,two,0,BigInt("4010000000000000",16),latency=86)
        run(fp(3),one,two,0,BigInt("3fe0000000000000",16),latency=87)
        run(fp(11),BigInt("4010000000000000",16),0,0,two,latency=87)
        run(fp(11),two,0,0,BigInt("3ff6a09e667f3bcd",16),flags=1,latency=87)
        run(fp(3),one,0,0,BigInt("7ff0000000000000",16),flags=8,latency=22)
        run(fp(11),BigInt("bff0000000000000",16),0,0,BigInt("7ff8000000000000",16),flags=16,latency=22)
        run(fp(4),one,BigInt("8000000000000000",16),0,BigInt("bff0000000000000",16),latency=20)
        run(fp(5),one,two,0,one,latency=20)
        run(fp(20,1),one,two,0,1,latency=20)
        run(fp(28,1),one,0,0,64,latency=20)
        run(fp(30,0,0,false),0x1234,0,0,BigInt("ffffffff00001234",16),latency=20)
        run(fp(26),2,0,0,two,latency=21)
        run(fp(24),two,0,0,2,latency=26)
        run(fp(8,0,0,true),BigInt("ffffffff3f800000",16),0,0,one,latency=21)
        run(fp(8,0,1,false),one,0,0,BigInt("ffffffff3f800000",16),latency=21)
        // Dynamic rounding and an invalid dynamic frm both follow the SV's
        // fallback-to-RNE behaviour at the FPU boundary.
        run(fp(0,7),one,BigInt("3ca0000000000000",16),0,one+1,flags=1,latency=31,frm=3)
        run(fp(0,7),one,BigInt("3ca0000000000000",16),0,one,flags=1,latency=31,frm=255)
        val fmas = Seq(0x43 -> "4014000000000000", 0x47 -> "4008000000000000", 0x4b -> "c008000000000000", 0x4f -> "c014000000000000")
        for ((opcode,value) <- fmas) run((BigInt(1)<<25)|opcode,two,two,one,BigInt(value,16),latency=98)
      }
    }
  }
}

class FPDivSqrtSpec extends AnyFunSpec with ChiselSim {
  describe("FPDivSqrt") {
    it("advances 64 real quotient/root iterations and holds its response") {
      simulate(new FPDivSqrt) { dut =>
        def run(sqrt: Boolean, a: BigInt, b: BigInt, scale: Int, expected: BigInt): Unit = {
          dut.io.req_valid.poke(true.B); dut.io.req_sqrt.poke(sqrt.B); dut.io.req_sign.poke(false.B); dut.io.req_significand_a.poke(a.U); dut.io.req_significand_b.poke(b.U); dut.io.req_scale.poke(scale.S)
          dut.io.resp_ready.poke(false.B); dut.io.req_ready.expect(true.B); dut.clock.step(); dut.io.req_valid.poke(false.B)
          for (_ <- 0 until 64) { dut.io.resp_valid.expect(false.B); dut.clock.step() }
          dut.io.resp_valid.expect(true.B); dut.io.resp_magnitude.expect(expected.U); dut.io.req_ready.expect(false.B)
          dut.clock.step(); dut.io.resp_valid.expect(true.B)
          dut.io.resp_ready.poke(true.B); dut.clock.step(); dut.io.busy.expect(false.B)
        }
        // 1/2: quotient is 0.5 * 2^64.  The raw root is sqrt(sig << 64).
        run(false,BigInt(1)<<52,BigInt(1)<<53,0,BigInt(1)<<63)
        run(true,BigInt(1)<<52,0,0,BigInt(1)<<58)
      }
    }
  }
}
