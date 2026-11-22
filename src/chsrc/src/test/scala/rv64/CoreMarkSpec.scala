package rv64

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funspec.AnyFunSpec

import java.nio.file.{Files, Paths}

/** ChiselSim twin of svsrc/coremark/main.cpp.
  *
  * Loads the ten-iteration CoreMark flat binary named by COREMARK_BIN at
  * address 0 (separate instruction and data images, NOP-filled tail), models a
  * zero-wait instruction port and a 64-bit little-endian always-ready data
  * port with byte-lane write enables, and detects completion through the MMIO
  * magic store of "COREMARK" to 0x10000000 with wmask 0xff.  Wall-clock timing
  * covers only the post-reset simulation loop, exactly like the Verilator
  * driver, and reports cycles-per-wall-second as the native chiselsim speed.
  *
  * Optional environment knobs (diagnostics only):
  *   COREMARK_MAX_CYCLES - override the 1e9-cycle completion guard.
  */
class CoreMarkSpec extends AnyFunSpec with ChiselSim {
  private val MemoryBytes = 128 * 1024
  private val DoneAddr = BigInt(0x10000000)
  private val DoneMagic = BigInt("434f52454d41524b", 16) // "COREMARK"
  private val DefaultMaxCycles = 1000000000L
  private val ProgressStride = 250000L

  it("runs the CoreMark image until the MMIO magic completion store") {
    val binPath = sys.env.getOrElse("COREMARK_BIN", "").trim
    if (binPath.isEmpty) cancel("COREMARK_BIN is required and must name the ten-iteration flat binary")
    val path = Paths.get(binPath)
    if (!Files.isRegularFile(path)) cancel(s"cannot open COREMARK_BIN: $binPath")
    val image = Files.readAllBytes(path)
    if (image.isEmpty || image.length > MemoryBytes)
      cancel(s"COREMARK_BIN size must be in 1..$MemoryBytes bytes; got ${image.length}")

    // Match Vul: independent instruction/data images, zeroed data, NOP tail.
    val imem = new Array[Int](MemoryBytes / 4)
    val dmem = new Array[Byte](MemoryBytes)
    System.arraycopy(image, 0, dmem, 0, image.length)
    var i = 0
    while (i < image.length) {
      imem(i / 4) |= (image(i).toInt & 0xff) << ((i % 4) * 8)
      i += 1
    }
    for (w <- (image.length + 3) / 4 until MemoryBytes / 4) imem(w) = 0x13
    val loadedWords = (image.length + 3) / 4

    val maxCycles = sys.env.get("COREMARK_MAX_CYCLES").map(_.toLong).getOrElse(DefaultMaxCycles)

    simulate(new Core) { dut =>
      dut.io.dmem_ready.poke(true.B) // the data port is always ready
      val start = System.nanoTime()
      var cycles = 0L
      var done = false
      var observedMagic = BigInt(0)
      while (!done && cycles < maxCycles) {
        // Pre-edge combinational view, like the reference driver's eval().
        val fetchAddr = dut.io.ifetch_addr.peek().litValue
        val fetchValid = dut.io.ifetch_valid.peek().litToBoolean
        if (fetchValid && ((fetchAddr & 3) != 0 || fetchAddr >= MemoryBytes))
          fail(f"invalid instruction fetch address: 0x$fetchAddr%016x")
        val word = if (fetchAddr < MemoryBytes) imem((fetchAddr >> 2).toInt) else 0x13
        dut.io.ifetch_inst.poke((word & 0xffffffffL).U)

        val dmemValid = dut.io.dmem_valid.peek().litToBoolean
        val dmemWrite = dut.io.dmem_write.peek().litToBoolean
        val dmemAddr = dut.io.dmem_addr.peek().litValue
        if (dmemValid && dmemAddr != DoneAddr) {
          if ((dmemAddr & 7) != 0 || dmemAddr > MemoryBytes - 8)
            fail(f"invalid data address: 0x$dmemAddr%016x")
          var rdata = BigInt(0)
          var lane = 0
          while (lane < 8) {
            rdata |= BigInt(dmem(((dmemAddr + lane) & 0xffffffff).toInt) & 0xff) << (8 * lane)
            lane += 1
          }
          dut.io.dmem_rdata.poke(rdata.U)
        }

        // Commit each accepted store exactly once at the accepting edge.
        if (dmemValid && dmemWrite) {
          if (dmemAddr == DoneAddr) {
            observedMagic = dut.io.dmem_wdata.peek().litValue
            val wmask = dut.io.dmem_wmask.peek().litValue
            if (wmask != 0xff || observedMagic != DoneMagic)
              fail(f"invalid CoreMark completion write: wmask=0x$wmask%02x wdata=0x$observedMagic%016x")
            done = true
          } else {
            val wdata = dut.io.dmem_wdata.peek().litValue
            val wmask = dut.io.dmem_wmask.peek().litValue.toInt
            var lane = 0
            while (lane < 8) {
              if (((wmask >> lane) & 1) == 1)
                dmem(((dmemAddr + lane) & 0xffffffff).toInt) = ((wdata >> (8 * lane)) & 0xff).toByte
              lane += 1
            }
          }
        }

        dut.clock.step()
        cycles += 1
        if (dut.io.error_pending.peek().litToBoolean)
          fail(f"Core error: code=${dut.io.error_code.peek().litValue} pc=0x${dut.io.error_pc.peek().litValue}%016x " +
            f"inst=0x${dut.io.error_inst.peek().litValue}%08x value=0x${dut.io.error_value.peek().litValue}%016x cycles=$cycles")
        if (!done && cycles % ProgressStride == 0) {
          val elapsed = (System.nanoTime() - start).toDouble / 1e9
          println(f"[coremark-chiselsim] progress cycles=$cycles rate=${cycles / elapsed}%.0f cycles/s elapsed=$elapsed%.1fs")
        }
      }
      val stop = System.nanoTime()

      if (!done) {
        val rate = cycles / ((System.nanoTime() - start).toDouble / 1e9)
        println(f"COREMARK_SIM_TIMEOUT cycles=$cycles rate=$rate%.0f max=$maxCycles (diagnostic run, image incomplete)")
        fail(f"CoreMark did not complete: cycles=$cycles pc=0x${dut.io.next_fetch_pc.peek().litValue}%016x")
      }
      if (dut.io.cycle_count.peek().litValue != cycles)
        fail(s"cycle accounting mismatch: local=$cycles core=${dut.io.cycle_count.peek().litValue}")

      val seconds = (stop - start).toDouble / 1e9
      val instret = dut.io.instret_count.peek().litValue
      val cpi = if (instret != 0) BigInt(cycles).toDouble / instret.toDouble else 0.0
      val predictions = dut.io.prediction_count.peek().litValue
      val mispredictions = dut.io.misprediction_count.peek().litValue
      val btbHits = dut.io.btb_hit_count.peek().litValue
      val accuracy = if (predictions != 0) 1.0 - mispredictions.toDouble / predictions.toDouble else 0.0
      val rate = if (seconds > 0) cycles.toDouble / seconds else 0.0
      println(f"COREMARK_SIM_RESULT cycles=$cycles wall_seconds=$seconds%.9f cycles_per_wall_second=$rate%.3f " +
        f"instret=$instret cpi=$cpi%.6f branch_predictions=$predictions branch_mispredictions=$mispredictions " +
        f"btb_hits=$btbHits branch_accuracy=$accuracy%.6f magic=0x$observedMagic%016x")
      println(f"[coremark-chiselsim] image_bytes=${image.length} loaded_words=$loadedWords backend=chiselsim(svsim-verilator)")
    }
  }
}
