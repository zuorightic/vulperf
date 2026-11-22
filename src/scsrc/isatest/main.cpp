// SystemC ISA test driver, the counterpart of svsrc/isatest/main.cpp.
//
// The driver is itself a SystemC testbench: the core under test is instantiated
// with an instruction memory, a byte-addressable data memory with configurable
// wait cycles and a monitor that stops a case when the retirement goal, the
// cycle limit or an error report is reached.
//
// stdin protocol and stdout JSON are identical to the Verilator driver, so the
// same isatest/*.json cases and the same Python scripts can drive either core:
//
//   <goal> <cycle limit> <wait cycles> <ninst> <nmem> <nwatch>
//   <ninst instructions>
//   <nmem> <address> <byte> pairs
//   <nwatch> watch addresses
#include "Core.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <systemc>
#include <vector>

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

[[noreturn]] void fatal(const std::string& message) {
    std::cerr << message << '\n';
    std::exit(1);
}

}  // namespace

// Combinational instruction memory: 4096 words, NOP (addi x0,x0,0) outside the
// image. Mirrors the memory behaviour of the Verilator driver.
SC_MODULE(InstructionMemory) {
    static constexpr unsigned WORDS = 4096;
    static constexpr uint32_t NOP = 0x00000013u;

    sc_core::sc_in<bool> valid{"valid"};
    sc_core::sc_in<u64> addr{"addr"};
    sc_core::sc_out<u32> inst{"inst"};

    std::array<uint32_t, WORDS> words{};

    SC_CTOR(InstructionMemory) {
        words.fill(NOP);
        SC_METHOD(read);
        sensitive << valid << addr;
    }

    void read() {
        if (!valid.read()) {
            inst.write(u32(NOP));
            return;
        }
        const uint64_t pc = addr.read().to_uint64();
        if ((pc & 3) != 0 || pc / 4 >= WORDS)
            fatal("instruction address out of range/alignment");
        inst.write(u32(words[pc / 4]));
    }
};

// Byte-addressable data memory that answers generated valid/ready transactions
// after a configurable number of wait cycles.
//
// It samples requests in the low clock phase (the half cycle before the core's
// accepting edge), exactly like the Verilator driver, which evaluates its
// memory model at `clk=0` and commits stores before the following rising edge.
// Sampling here instead of on the rising edge matters because the core's
// dmem_* outputs are combinational: at a rising edge they are simultaneously
// being updated, so an edge-sampled model would race with them.
//
// Stores commit exactly once, on the accepting transaction. Protocol violations
// (misaligned/out-of-range access, requests that change or disappear while
// back-pressured) terminate the case with a diagnostic.
SC_MODULE(DataMemory) {
    static constexpr unsigned BYTES = 65536;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> rstn{"rstn"};
    sc_core::sc_in<bool> valid{"valid"};
    sc_core::sc_in<bool> write{"write"};
    sc_core::sc_in<u64> addr{"addr"};
    sc_core::sc_in<u64> wdata{"wdata"};
    sc_core::sc_in<u8> wmask{"wmask"};
    sc_core::sc_out<bool> ready{"ready"};
    sc_core::sc_out<u64> rdata{"rdata"};

    std::array<uint8_t, BYTES> mem{};
    unsigned wait_cycles{0};

    SC_CTOR(DataMemory) {
        SC_METHOD(eval);
        sensitive << clk.neg() << valid << write << addr << wdata << wmask;
    }

    void eval() {
        if (clk.negedge()) seq();
        comb();
    }

    void seq() {
        const uint64_t a = addr.read().to_uint64();
        const bool v = valid.read();
        if (v && (((a & 7) != 0) || a > BYTES - 8))
            fatal("data address out of range/alignment");

        // Decision for the cycle that is about to start, made before the wait
        // counter is advanced, exactly like the Verilator driver's `waited`.
        st_ready = v && (st_waited >= wait_cycles);
        if (v && !st_ready) {
            if (st_stalled && (saved_addr != a || saved_data != wdata.read() ||
                               saved_mask != wmask.read() || saved_write != write.read()))
                fatal("memory request changed under backpressure");
            st_stalled = true;
            saved_addr = a;
            saved_data = wdata.read();
            saved_mask = wmask.read();
            saved_write = write.read();
            st_waited = st_waited + 1;
        } else {
            if (st_stalled && !v) fatal("memory request dropped under backpressure");
            if (v) {  // accepting transaction
                if (write.read()) {
                    for (unsigned lane = 0; lane < 8; ++lane)
                        if (wmask.read()[lane].to_bool())
                            mem[a + lane] = uint8_t(wdata.read().to_uint64() >> (8 * lane));
                }
            }
            st_stalled = false;
            st_waited = 0;
        }
    }

    void comb() {
        const uint64_t a = addr.read().to_uint64();
        const bool v = valid.read();
        ready.write(st_ready && v);
        u64 data{0};
        if (v) {
            for (unsigned lane = 0; lane < 8; ++lane)
                data = u64(data | (u64(mem[a + lane]) << (8 * lane)));
        }
        rdata.write(data);
    }

    // state
    unsigned st_waited{0};
    bool st_stalled{false};
    bool st_ready{false};
    uint64_t saved_addr{0}, saved_data{0};
    unsigned saved_mask{0};
    bool saved_write{false};
};

// Testbench top: core under test, memories, clock and result monitor.
SC_MODULE(IsaTop) {
    sc_signal<bool> clk{"clk"};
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

    Core dut{"dut"};
    InstructionMemory imem{"imem"};
    DataMemory dmem{"dmem"};

    // Test program and run limits.
    uint64_t goal{0}, limit{0};
    std::vector<uint64_t> watch;

    SC_HAS_PROCESS(IsaTop);
    explicit IsaTop(sc_module_name nm) : sc_module(nm) {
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
        dmem.rstn(rstn);
        dmem.valid(dmem_valid);
        dmem.write(dmem_write);
        dmem.addr(dmem_addr);
        dmem.wdata(dmem_wdata);
        dmem.wmask(dmem_wmask);
        dmem.ready(dmem_ready);
        dmem.rdata(dmem_rdata);

        SC_THREAD(clock_gen);
        SC_THREAD(monitor);
    }

    void clock_gen() {
        clk.write(true);
        while (true) {
            wait(5, SC_NS);
            clk.write(false);
            wait(5, SC_NS);
            clk.write(true);
        }
    }

    // Runs one clock cycle and stops the case on the same conditions as the
    // Verilator driver: retirement goal, cycle limit or a reported error.
    void monitor() {
        rstn.write(false);
        wait(clk.negedge_event());
        wait(clk.posedge_event());  // reset edge, as in the Verilator driver
        wait(clk.negedge_event());
        rstn.write(true);
        while (cycle_count.read() < limit && instret_count.read() < goal &&
               !error_pending.read()) {
            wait(clk.posedge_event());
            wait(clk.negedge_event());
        }
        report();
        sc_core::sc_stop();
    }

    void report() const {
        std::cout << "{\"cycles\":" << cycle_count.read().to_uint64()
                  << ",\"instret\":" << instret_count.read().to_uint64()
                  << ",\"fflags\":" << fflags.read().to_uint()
                  << ",\"frm\":" << frm.read().to_uint()
                  << ",\"error\":" << unsigned(error_pending.read())
                  << ",\"error_code\":" << error_code.read().to_uint()
                  << ",\"error_pc\":" << error_pc.read().to_uint64()
                  << ",\"error_inst\":" << error_inst.read().to_uint64()
                  << ",\"error_value\":" << error_value.read().to_uint64()
                  << ",\"predictions\":" << prediction_count.read().to_uint64()
                  << ",\"mispredictions\":" << misprediction_count.read().to_uint64()
                  << ",\"btb_hits\":" << btb_hit_count.read().to_uint64() << ",\"registers\":[";
        for (unsigned i = 0; i < 32; ++i)
            std::cout << (i ? "," : "") << registers[i].read().to_uint64();
        std::cout << "],\"float_registers\":[";
        for (unsigned i = 0; i < 32; ++i)
            std::cout << (i ? "," : "") << float_registers[i].read().to_uint64();
        std::cout << "],\"memory\":[";
        for (unsigned i = 0; i < watch.size(); ++i)
            std::cout << (i ? "," : "") << unsigned(dmem.mem[watch[i]]);
        std::cout << "]}\n";
    }
};

int sc_main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    sc_core::sc_set_time_resolution(1, sc_core::SC_NS);
    IsaTop tb("tb");
    try {
        unsigned ninst = 0, nmem = 0, nwatch = 0, wait_cycles = 0;
        if (!(std::cin >> tb.goal >> tb.limit >> wait_cycles >> ninst >> nmem >> nwatch) ||
            ninst > InstructionMemory::WORDS || tb.limit == 0)
            throw std::runtime_error("invalid test header");
        tb.dmem.wait_cycles = wait_cycles;
        for (unsigned i = 0; i < ninst; ++i)
            if (!(std::cin >> tb.imem.words[i])) throw std::runtime_error("invalid instruction");
        for (unsigned i = 0; i < nmem; ++i) {
            uint64_t address, value;
            if (!(std::cin >> address >> value) || address >= DataMemory::BYTES || value > 255)
                throw std::runtime_error("invalid memory byte");
            tb.dmem.mem[address] = uint8_t(value);
        }
        tb.watch.resize(nwatch);
        for (auto& address : tb.watch)
            if (!(std::cin >> address) || address >= DataMemory::BYTES)
                throw std::runtime_error("invalid watch address");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    sc_core::sc_start();
    return 0;
}
