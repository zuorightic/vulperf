// SystemC CoreMark driver, the counterpart of svsrc/coremark/main.cpp.
//
// Loads the same ten-iteration bare-metal flat image as the VUL and Verilator
// drivers (path from the COREMARK_BIN environment variable), runs it on the
// SystemC core in scsrc/core, and reports the simulation efficiency of the
// loop that runs from reset release to the MMIO completion store.
//
//   COREMARK_BIN=/path/to/coremark.bin scsrc/coremark/obj_dir/coremark
//
// The image is 1..131072 bytes, loaded at address 0 with independent
// instruction and data images: instruction words are padded with NOP and the
// data tail stays zeroed. The data port is always ready and returns 64-bit
// little-endian reads; stores commit byte-wise exactly once. A store to
// 0x10000000 with write mask 0xff and data 0x434f52454d41524b ("COREMARK")
// signals completion; a wrong value, an out-of-range or misaligned access, a
// core error, or no completion within 10^9 cycles fails with a nonzero status.
#include "Core.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <systemc>

using sc_core::sc_module;
using sc_core::sc_module_name;
using sc_core::sc_signal;
using sc_core::SC_NS;

using u3 = sc_dt::sc_uint<3>;
using u4 = sc_dt::sc_uint<4>;
using u5 = sc_dt::sc_uint<5>;
using u6 = sc_dt::sc_uint<6>;
using u8 = sc_dt::sc_uint<8>;
using u32 = sc_dt::sc_uint<32>;
using u64 = sc_dt::sc_uint<64>;

namespace {

constexpr uint64_t MEMORY_BYTES = 128 * 1024;
constexpr uint64_t DONE_ADDR = 0x10000000ULL;
constexpr uint64_t DONE_MAGIC = 0x434f52454d41524bULL;
constexpr uint64_t MAX_CYCLES = 1000000000ULL;
constexpr uint32_t NOP = 0x00000013u;

[[noreturn]] void fatal(const std::string& message) {
    std::fprintf(stderr, "%s\n", message.c_str());
    std::exit(1);
}

}  // namespace

// Combinational instruction memory over the 128 KiB image space.
SC_MODULE(InstructionMemory) {
    static constexpr size_t WORDS = MEMORY_BYTES / 4;

    sc_core::sc_in<bool> valid{"valid"};
    sc_core::sc_in<u64> addr{"addr"};
    sc_core::sc_out<u32> inst{"inst"};

    std::array<uint32_t, WORDS> words{};

    SC_CTOR(InstructionMemory) {
        // Zero-initialised like the Verilator driver: the loader ORs the image
        // bytes in and then fills the trailing words with NOP. Pre-filling with
        // NOP would corrupt every loaded word (e.g. 0x00062f863 | 0x13).
        SC_METHOD(read);
        sensitive << valid << addr;
    }

    void read() {
        if (!valid.read()) {
            inst.write(u32(NOP));
            return;
        }
        const uint64_t pc = addr.read().to_uint64();
        if ((pc & 3) != 0 || pc >= MEMORY_BYTES)
            fatal("invalid instruction fetch address: 0x" + hex(pc));
        inst.write(u32(words[pc / 4]));
    }

    static std::string hex(uint64_t value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%016llx", (unsigned long long)value);
        return buffer;
    }
};

// Always-ready byte-addressable data memory with the CoreMark MMIO completion
// register. Requests are sampled in the low clock phase, i.e. before the
// accepting edge, exactly like the Verilator driver evaluates its memory at
// clk=0; the core's dmem_* outputs are combinational, so edge sampling would
// race with them.
SC_MODULE(DataMemory) {
    static constexpr size_t BYTES = MEMORY_BYTES;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> valid{"valid"};
    sc_core::sc_in<bool> write{"write"};
    sc_core::sc_in<u64> addr{"addr"};
    sc_core::sc_in<u64> wdata{"wdata"};
    sc_core::sc_in<u8> wmask{"wmask"};
    sc_core::sc_out<bool> ready{"ready"};
    sc_core::sc_out<u64> rdata{"rdata"};

    std::array<uint8_t, BYTES> mem{};

    SC_CTOR(DataMemory) {
        SC_METHOD(eval);
        sensitive << clk.neg() << valid << write << addr << wdata << wmask;
    }

    void eval() {
        if (clk.negedge()) commit();
        comb();
    }

    void commit() {
        if (!valid.read() || !write.read()) return;
        const uint64_t a = addr.read().to_uint64();
        if (a == DONE_ADDR) return;  // MMIO: the monitor checks the magic value
        if ((a & 7) != 0 || a > BYTES - 8)
            fatal("invalid data address: 0x" + InstructionMemory::hex(a));
        for (unsigned lane = 0; lane < 8; ++lane)
            if (wmask.read()[lane].to_bool())
                mem[a + lane] = uint8_t(wdata.read().to_uint64() >> (8 * lane));
    }

    void comb() {
        const uint64_t a = addr.read().to_uint64();
        ready.write(true);
        u64 data{0};
        if (valid.read() && a != DONE_ADDR) {
            if ((a & 7) != 0 || a > BYTES - 8)
                fatal("invalid data address: 0x" + InstructionMemory::hex(a));
            for (unsigned lane = 0; lane < 8; ++lane)
                data = u64(data | (u64(mem[a + lane]) << (8 * lane)));
        }
        rdata.write(data);
    }
};

// Bench top: core under test, memories, clock and the timed run monitor.
SC_MODULE(CoreMarkTop) {
    // sc_clock instead of a clock thread: the built-in clock is scheduled by
    // the kernel directly and is measurably cheaper per simulated cycle
    // (about 5% on this benchmark).
    sc_core::sc_clock clk{"clk", sc_core::sc_time(10, sc_core::SC_NS), 0.5,
                          sc_core::SC_ZERO_TIME, true};
    sc_signal<bool> rstn{"rstn"};

    sc_signal<bool> ifetch_valid{"ifetch_valid"};
    sc_signal<u64> ifetch_addr{"ifetch_addr"};
    sc_signal<u32> ifetch_inst{"ifetch_inst"};
    sc_signal<bool> dmem_valid{"dmem_valid"};
    sc_signal<bool> dmem_write{"dmem_write"};
    sc_signal<u64> dmem_addr{"dmem_addr"};
    sc_signal<u64> dmem_wdata{"dmem_wdata"};
    sc_signal<u8> dmem_wmask{"dmem_wmask"};
    sc_signal<bool> dmem_ready{"dmem_ready"};
    sc_signal<u64> dmem_rdata{"dmem_rdata"};
    sc_signal<u64> cycle_count{"cycle_count"};
    sc_signal<u64> instret_count{"instret_count"};
    sc_signal<u64> next_fetch_pc{"next_fetch_pc"};
    sc_signal<u5> fflags{"fflags"};
    sc_signal<u3> frm{"frm"};
    sc_signal<u4> pipeline_valid{"pipeline_valid"};
    sc_signal<bool> muldiv_busy{"muldiv_busy"};
    sc_signal<u6> muldiv_remaining{"muldiv_remaining"};
    sc_signal<bool> fpu_busy{"fpu_busy"};
    sc_signal<bool> error_pending{"error_pending"};
    sc_signal<u3> error_code{"error_code"};
    sc_signal<u64> error_pc{"error_pc"};
    sc_signal<u64> error_value{"error_value"};
    sc_signal<u32> error_inst{"error_inst"};
    sc_signal<u64> prediction_count{"prediction_count"};
    sc_signal<u64> misprediction_count{"misprediction_count"};
    sc_signal<u64> btb_hit_count{"btb_hit_count"};
    sc_core::sc_vector<sc_signal<u64>> registers{"registers", 32};
    sc_core::sc_vector<sc_signal<u64>> float_registers{"float_registers", 32};

    Core dut;
    InstructionMemory imem{"imem"};
    DataMemory dmem{"dmem"};

    uint64_t max_cycles{MAX_CYCLES};
    uint64_t trace_cycles{0};  // COREMARK_TRACE: dump the first N cycles

    SC_HAS_PROCESS(CoreMarkTop);
    explicit CoreMarkTop(sc_module_name nm, bool export_regfile = true)
        : sc_module(nm), dut("dut", 0, export_regfile) {
        dut.clk(clk);
        dut.rstn(rstn);
        dut.ifetch_valid(ifetch_valid);
        dut.ifetch_addr(ifetch_addr);
        dut.ifetch_inst(ifetch_inst);
        dut.dmem_valid(dmem_valid);
        dut.dmem_write(dmem_write);
        dut.dmem_addr(dmem_addr);
        dut.dmem_wdata(dmem_wdata);
        dut.dmem_wmask(dmem_wmask);
        dut.dmem_ready(dmem_ready);
        dut.dmem_rdata(dmem_rdata);
        dut.cycle_count(cycle_count);
        dut.instret_count(instret_count);
        dut.next_fetch_pc(next_fetch_pc);
        dut.fflags(fflags);
        dut.frm(frm);
        dut.pipeline_valid(pipeline_valid);
        dut.muldiv_busy(muldiv_busy);
        dut.muldiv_remaining(muldiv_remaining);
        dut.fpu_busy(fpu_busy);
        dut.error_pending(error_pending);
        dut.error_code(error_code);
        dut.error_pc(error_pc);
        dut.error_value(error_value);
        dut.error_inst(error_inst);
        dut.prediction_count(prediction_count);
        dut.misprediction_count(misprediction_count);
        dut.btb_hit_count(btb_hit_count);
        dut.registers.bind(registers);
        dut.float_registers.bind(float_registers);

        imem.valid(ifetch_valid);
        imem.addr(ifetch_addr);
        imem.inst(ifetch_inst);

        dmem.clk(clk);
        dmem.valid(dmem_valid);
        dmem.write(dmem_write);
        dmem.addr(dmem_addr);
        dmem.wdata(dmem_wdata);
        dmem.wmask(dmem_wmask);
        dmem.ready(dmem_ready);
        dmem.rdata(dmem_rdata);

        SC_THREAD(run);
    }

    void run() {
        // Reset: one rising edge with rstn low, then release in the low phase,
        // matching the Verilator driver's reset sequence.
        rstn.write(false);
        wait(clk.negedge_event());
        wait(clk.posedge_event());
        wait(clk.negedge_event());
        rstn.write(true);

        uint64_t cycles = 0, observed_magic = 0;
        bool done = false;
        const auto start = std::chrono::steady_clock::now();
        while (!done && cycles < max_cycles) {
            // Inspect the transaction the core presents for this cycle; the
            // completion store is accepted by the rising edge that follows.
            if (cycles < trace_cycles) {
                std::fprintf(stderr, "cycle=%llu pc=0x%016llx inst=0x%08x valid=%u\n",
                             (unsigned long long)cycles, ifetch_addr.read().to_uint64(),
                             ifetch_inst.read().to_uint(), unsigned(ifetch_valid.read()));
            }
            if (dmem_valid.read() && dmem_write.read() &&
                dmem_addr.read().to_uint64() == DONE_ADDR) {
                observed_magic = dmem_wdata.read().to_uint64();
                if (dmem_wmask.read().to_uint() != 0xff || observed_magic != DONE_MAGIC) {
                    std::fprintf(stderr,
                                 "invalid CoreMark completion write: wmask=0x%02x "
                                 "wdata=0x%016llx\n",
                                 dmem_wmask.read().to_uint(), (unsigned long long)observed_magic);
                    std::exit(1);
                }
                done = true;
            }
            wait(clk.posedge_event());  // accepting edge
            wait(clk.negedge_event());
            ++cycles;
            if (cycles < trace_cycles) {
                std::fprintf(stderr, "  after cycle %llu: instret=%llu registers",
                             (unsigned long long)cycles, instret_count.read().to_uint64());
                for (unsigned i = 1; i < 8; ++i)
                    std::fprintf(stderr, " x%u=0x%llx", i,
                                 (unsigned long long)registers[i].read().to_uint64());
                std::fprintf(stderr, "\n");
            }
            if (error_pending.read()) {
                std::fprintf(stderr,
                             "Core error: code=%u pc=0x%016llx inst=0x%08x value=0x%016llx "
                             "cycles=%llu\n",
                             error_code.read().to_uint(), error_pc.read().to_uint64(),
                             error_inst.read().to_uint(), error_value.read().to_uint64(),
                             (unsigned long long)cycles);
                std::exit(1);
            }
        }
        const auto stop = std::chrono::steady_clock::now();

        if (!done) {
            std::fprintf(stderr, "CoreMark did not complete: cycles=%llu pc=0x%016llx\n",
                         (unsigned long long)cycles, next_fetch_pc.read().to_uint64());
            std::exit(1);
        }
        if (cycle_count.read().to_uint64() != cycles) {
            std::fprintf(stderr, "cycle accounting mismatch: local=%llu core=%llu\n",
                         (unsigned long long)cycles, cycle_count.read().to_uint64());
            std::exit(1);
        }

        const double seconds = std::chrono::duration<double>(stop - start).count();
        const double cpi = instret_count.read().to_uint64()
                               ? double(cycles) / double(instret_count.read().to_uint64())
                               : 0.0;
        const double accuracy =
            prediction_count.read().to_uint64()
                ? 1.0 - double(misprediction_count.read().to_uint64()) /
                            double(prediction_count.read().to_uint64())
                : 0.0;
        std::printf(
            "COREMARK_SIM_RESULT cycles=%llu wall_seconds=%.9f cycles_per_wall_second=%.3f "
            "instret=%llu cpi=%.6f branch_predictions=%llu branch_mispredictions=%llu "
            "btb_hits=%llu branch_accuracy=%.6f magic=0x%016llx\n",
            (unsigned long long)cycles, seconds, seconds > 0 ? double(cycles) / seconds : 0.0,
            (unsigned long long)instret_count.read().to_uint64(), cpi,
            (unsigned long long)prediction_count.read().to_uint64(),
            (unsigned long long)misprediction_count.read().to_uint64(),
            (unsigned long long)btb_hit_count.read().to_uint64(), accuracy,
            (unsigned long long)observed_magic);
        std::fflush(stdout);
        sc_core::sc_stop();
    }
};

int sc_main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const char* path = std::getenv("COREMARK_BIN");
    if (!path || !*path) {
        std::fprintf(stderr,
                     "COREMARK_BIN is required and must name the ten-iteration flat binary\n");
        return 2;
    }
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        std::fprintf(stderr, "cannot open COREMARK_BIN: %s\n", path);
        return 2;
    }
    const std::streamsize size = input.tellg();
    if (size <= 0 || uint64_t(size) > MEMORY_BYTES) {
        std::fprintf(stderr, "COREMARK_BIN size must be in 1..131072 bytes; got %lld\n",
                     (long long)size);
        return 2;
    }

    // The register-file observation ports (64 ports) are dumped every cycle by
    // default; CoreMark does not need them, so long benchmark runs can skip
    // that debug traffic. Set COREMARK_EXPORT_REGFILE=1 to include it.
    const char* export_env = std::getenv("COREMARK_EXPORT_REGFILE");
    const bool export_regfile = export_env && *export_env && *export_env != '0';
    // COREMARK_TRACE=N dumps the first N cycles (fetch stream and integer
    // registers) to stderr; it forces the register export on.
    const char* trace_env = std::getenv("COREMARK_TRACE");
    const uint64_t trace_cycles = (trace_env && *trace_env)
                                      ? std::strtoull(trace_env, nullptr, 0)
                                      : 0;

    sc_core::sc_set_time_resolution(1, sc_core::SC_NS);
    CoreMarkTop tb("tb", export_regfile || trace_cycles != 0);
    tb.trace_cycles = trace_cycles;
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(tb.dmem.mem.data()), size)) {
        std::fprintf(stderr, "failed to read COREMARK_BIN: %s\n", path);
        return 2;
    }
    // Match Vul: independent instruction/data images, zeroed data and trailing
    // instruction words filled with NOP.
    for (size_t i = 0; i < size_t(size); ++i)
        tb.imem.words[i / 4] |= uint32_t(uint8_t(tb.dmem.mem[i])) << ((i % 4) * 8);
    for (size_t i = (size_t(size) + 3) / 4; i < InstructionMemory::WORDS; ++i)
        tb.imem.words[i] = NOP;

    sc_core::sc_start();
    return 0;
}
