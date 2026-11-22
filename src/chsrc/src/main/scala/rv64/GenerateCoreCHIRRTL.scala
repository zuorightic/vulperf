package rv64

import chisel3._
import scala.language.reflectiveCalls
import circt.stage.ChiselStage

// Pure combinational host-memory reads. C++ commits writes once before the
// accepting step. Epoch retriggers reads for consecutive same-address accesses.
class CoreMarkIFetch extends BlackBox {
  val io = IO(new Bundle {
    val valid = Input(Bool())
    val addr = Input(UInt(64.W))
    val inst = Output(UInt(32.W))
  })
}
class CoreMarkDRead extends BlackBox {
  val io = IO(new Bundle {
    val valid = Input(Bool())
    val addr = Input(UInt(64.W))
    val epoch = Input(UInt(64.W))
    val data = Output(UInt(64.W))
  })
}
class CoreMarkGSIM extends Module {
  // Export only scalar harness ports: GSIM ed45bc9 emits invalid C++ getters
  // for top-level Vec outputs. The Core itself is unchanged.
  val io = IO(new Bundle {
    val ifetch_valid = Output(Bool())
    val ifetch_addr = Output(UInt(64.W))
    val dmem_valid = Output(Bool())
    val dmem_write = Output(Bool())
    val dmem_addr = Output(UInt(64.W))
    val dmem_wdata = Output(UInt(64.W))
    val dmem_wmask = Output(UInt(8.W))
    val dmem_ready = Output(Bool())
    val cycle_count = Output(UInt(64.W))
    val instret_count = Output(UInt(64.W))
    val next_fetch_pc = Output(UInt(64.W))
    val error_pending = Output(Bool())
    val error_code = Output(UInt(3.W))
    val error_pc = Output(UInt(64.W))
    val error_value = Output(UInt(64.W))
    val error_inst = Output(UInt(32.W))
    val prediction_count = Output(UInt(64.W))
    val misprediction_count = Output(UInt(64.W))
    val btb_hit_count = Output(UInt(64.W))
  })
  val core = Module(new Core)
  val imem = Module(new CoreMarkIFetch)
  val dmem = Module(new CoreMarkDRead)
  imem.io.valid := core.io.ifetch_valid
  imem.io.addr := core.io.ifetch_addr
  core.io.ifetch_inst := imem.io.inst
  dmem.io.valid := core.io.dmem_valid
  dmem.io.addr := core.io.dmem_addr
  dmem.io.epoch := core.io.cycle_count
  core.io.dmem_ready := true.B
  core.io.dmem_rdata := dmem.io.data
  io.ifetch_valid := core.io.ifetch_valid
  io.ifetch_addr := core.io.ifetch_addr
  io.dmem_valid := core.io.dmem_valid
  io.dmem_write := core.io.dmem_write
  io.dmem_addr := core.io.dmem_addr
  io.dmem_wdata := core.io.dmem_wdata
  io.dmem_wmask := core.io.dmem_wmask
  io.dmem_ready := core.io.dmem_ready
  io.cycle_count := core.io.cycle_count
  io.instret_count := core.io.instret_count
  io.next_fetch_pc := core.io.next_fetch_pc
  io.error_pending := core.io.error_pending
  io.error_code := core.io.error_code
  io.error_pc := core.io.error_pc
  io.error_value := core.io.error_value
  io.error_inst := core.io.error_inst
  io.prediction_count := core.io.prediction_count
  io.misprediction_count := core.io.misprediction_count
  io.btb_hit_count := core.io.btb_hit_count
}

/** Direct Chisel -> CHIRRTL; no firtool or SystemVerilog lowering. */
object GenerateCoreCHIRRTL extends App {
  ChiselStage.emitCHIRRTLFile(new CoreMarkGSIM, args = args)
}
