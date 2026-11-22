package rv64

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funspec.AnyFunSpec

import scala.util.Random

/** Cycle-level test for the pipelined partial-product MDU.
  * Uses Chisel 7 ChiselSim APIs rather than a generated-RTL C++ testbench.
  */
class MDUSpec extends AnyFunSpec with ChiselSim {
  private val Mod64 = BigInt(1) << 64
  private val Mask64 = Mod64 - 1
  private val Mask32 = (BigInt(1) << 32) - 1

  private def signed(value: BigInt, width: Int): BigInt = {
    val bit = BigInt(1) << (width - 1)
    val masked = value & ((bit << 1) - 1)
    if ((masked & bit) != 0) masked - (bit << 1) else masked
  }
  private def wordResult(value: BigInt): BigInt = signed(value, 32) & Mask64

  private def reference(op: Int, word: Boolean, a: BigInt, b: BigInt): BigInt = {
    val width = if (word) 32 else 64
    val mask = if (word) Mask32 else Mask64
    val x = a & mask
    val y = b & mask
    val sx = signed(x, width)
    val sy = signed(y, width)
    val raw = op match {
      case 1 => x * y
      case 2 => sx * sy >> 64
      case 3 => sx * y >> 64
      case 4 => x * y >> 64
      case 5 => if (y == 0) Mask64 else sx / sy
      case 6 => if (y == 0) Mask64 else x / y
      case 7 => if (y == 0) x else sx % sy
      case 8 => if (y == 0) x else x % y
    }
    val bits = raw & Mask64
    if (word) wordResult(bits) else bits
  }

  describe("MDU") {
    it("implements the blocked partial-product multiplier, one-bit-per-cycle divider, and blocking handshakes") {
      simulate(new MDU) { dut =>
        def run(op: Int, word: Boolean, a: BigInt, b: BigInt): Unit = {
          val expected = reference(op, word, a, b)
          val responseAge = if (op <= 4) 52 else 68
          dut.io.s1_valid.poke(true.B)
          dut.io.s1_op.poke(op.U)
          dut.io.s1_word.poke(word.B)
          dut.io.s1_lhs.poke((a & Mask64).U)
          dut.io.s1_rhs.poke((b & Mask64).U)
          dut.io.sn_valid.poke(false.B)
          dut.io.s1_ready.expect(true.B)
          dut.clock.step()
          dut.io.s1_valid.poke(false.B)

          for (age <- 0 until responseAge) {
            dut.io.busy.expect(true.B)
            dut.io.s1_ready.expect(false.B)
            dut.io.remaining.expect(math.min(responseAge - age, 63).U)
            dut.io.sn_ready.expect((age + 1 == responseAge).B)
            dut.clock.step()
          }
          dut.io.sn_ready.expect(true.B)
          dut.io.sn_result.expect(expected.U)

          // Backpressure must hold both the response and input not-ready.
          dut.io.s1_valid.poke(true.B)
          dut.io.s1_op.poke(1.U); dut.io.s1_word.poke(false.B)
          dut.io.s1_lhs.poke(123.U); dut.io.s1_rhs.poke(456.U)
          for (_ <- 0 until 3) {
            dut.io.sn_valid.poke(false.B)
            dut.io.sn_ready.expect(true.B)
            dut.io.s1_ready.expect(false.B)
            dut.io.sn_result.expect(expected.U)
            dut.io.remaining.expect(1.U)
            dut.clock.step()
          }
          dut.io.sn_valid.poke(true.B)
          dut.clock.step()
          dut.io.sn_valid.poke(false.B)
          dut.io.s1_valid.poke(false.B)
          dut.io.busy.expect(false.B)
          dut.io.s1_ready.expect(true.B)
          dut.io.sn_ready.expect(false.B)
          dut.io.remaining.expect(0.U)
        }

        // Directed RV64M corner cases, including divide-by-zero and min/-1.
        run(1, word = false, 7, 9)
        run(2, word = false, BigInt("8000000000000000", 16), 2)
        run(3, word = false, BigInt("fffffffffffffffd", 16), 9)
        run(4, word = false, Mask64, Mask64)
        run(5, word = false, -101, 9)
        run(7, word = false, -101, 9)
        run(5, word = true, BigInt("80000000", 16), Mask64)
        run(7, word = true, BigInt("80000000", 16), Mask64)
        run(5, word = false, 0x1234, 0)
        run(7, word = false, 0x1234, 0)

        val random = new Random(911)
        for (op <- 1 to 8; word <- Seq(false, true)) {
          if (!(word && op >= 2 && op <= 4)) {
            for (index <- 0 until 48) {
              val a = BigInt(64, random)
              val b = if (index == 0) BigInt(0) else BigInt(64, random)
              run(op, word, a, b)
            }
          }
        }
      }
    }
  }
}
