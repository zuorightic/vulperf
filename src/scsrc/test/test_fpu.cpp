// SystemC unit test for scsrc/core/FPU.h.
//
// Directed arithmetic/conversion/NaN-boxing cases with the exact response
// latency of the pipelined reference (misc 20, single-step conversions 21,
// float-to-int 26, add/subtract 21/31, multiply 21/86, fused 21/98, divide and
// square-root 22/87), input rejection while busy, output backpressure and
// reset during a pending division. When a vector file is given the recorded
// latencies are used as-is, so only vectors produced against this generation
// of the microarchitecture are meaningful.
#include "FPU.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <systemc>

using sc_core::sc_module;
using sc_core::sc_module_name;
using sc_core::sc_signal;
using sc_core::SC_NS;

using u5 = sc_dt::sc_uint<5>;
using u8 = sc_dt::sc_uint<8>;
using u32 = sc_dt::sc_uint<32>;
using u64 = sc_dt::sc_uint<64>;

struct FPU_TB : sc_module {
    sc_signal<bool> clk{"clk"};
    sc_signal<bool> rstn{"rstn"};
    sc_signal<bool> s1_valid{"s1_valid"};
    sc_signal<bool> s1_ready{"s1_ready"};
    sc_signal<u32> s1_inst{"s1_inst"};
    sc_signal<u64> s1_rs1{"s1_rs1"};
    sc_signal<u64> s1_rs2{"s1_rs2"};
    sc_signal<u64> s1_rs3{"s1_rs3"};
    sc_signal<u8> s1_frm{"s1_frm"};
    sc_signal<bool> sn_valid{"sn_valid"};
    sc_signal<bool> sn_ready{"sn_ready"};
    sc_signal<u64> sn_result{"sn_result"};
    sc_signal<u5> sn_fflags{"sn_fflags"};
    sc_signal<bool> busy{"busy"};

    FPU dut{"dut"};

    unsigned transactions{0};
    unsigned long long cycles{0};

    SC_HAS_PROCESS(FPU_TB);
    explicit FPU_TB(sc_module_name nm) : sc_module(nm) {
        dut.clk(clk);
        dut.rstn(rstn);
        dut.s1_valid(s1_valid);
        dut.s1_ready(s1_ready);
        dut.s1_inst(s1_inst);
        dut.s1_rs1(s1_rs1);
        dut.s1_rs2(s1_rs2);
        dut.s1_rs3(s1_rs3);
        dut.s1_frm(s1_frm);
        dut.sn_valid(sn_valid);
        dut.sn_ready(sn_ready);
        dut.sn_result(sn_result);
        dut.sn_fflags(sn_fflags);
        dut.busy(busy);
        SC_THREAD(clock_gen);
        SC_THREAD(stimulus);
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

    void step() {
        wait(clk.posedge_event());
        wait(clk.negedge_event());
    }

    void settle() { wait(1, SC_NS); }

    void check(bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FPU check failed: " << what << '\n';
            std::exit(1);
        }
    }

    void reset() {
        rstn.write(false);
        s1_valid.write(false);
        sn_valid.write(false);
        s1_inst.write(0);
        s1_rs1.write(0);
        s1_rs2.write(0);
        s1_rs3.write(0);
        s1_frm.write(0);
        wait(clk.negedge_event());
        step();
        rstn.write(true);
        settle();
    }

    // One transaction with the SV reference's exact handshake expectations.
    void run(unsigned inst, uint64_t rs1, uint64_t rs2, uint64_t rs3, uint64_t expected,
             unsigned flags = 0, unsigned latency = 3, unsigned frm = 0) {
        check(s1_ready.read() && !busy.read(), "idle before a new transaction");
        s1_valid.write(true);
        sn_valid.write(false);
        s1_inst.write(inst);
        s1_rs1.write(rs1);
        s1_rs2.write(rs2);
        s1_rs3.write(rs3);
        s1_frm.write(frm);
        settle();
        step();  // accepting edge; the next low phase is response age 1

        // Keep offering a different request: it must be rejected, including on
        // the response edge, which is also the last busy cycle.
        s1_inst.write(0);
        s1_rs1.write(0);
        s1_rs2.write(0);
        s1_rs3.write(0);
        s1_frm.write(0);
        for (unsigned age = 1; age < latency; ++age) {
            check(!sn_ready.read() && !s1_ready.read() && busy.read(), "busy until response age");
            step();
        }
        check(sn_ready.read() && !s1_ready.read() && busy.read(), "response at exact age");
        if (sn_result.read().to_uint64() != expected || sn_fflags.read().to_uint() != flags) {
            std::cerr << "inst " << std::hex << inst << " rs1 " << rs1 << " rs2 " << rs2
                      << " rs3 " << rs3 << " frm " << std::dec << frm << ": got " << std::hex
                      << sn_result.read().to_uint64() << '/' << std::dec
                      << sn_fflags.read().to_uint() << " expected " << std::hex << expected << '/'
                      << std::dec << flags << " latency " << latency << '\n';
            std::exit(1);
        }

        for (int i = 0; i < 3; ++i) {
            step();
            check(sn_ready.read() && !s1_ready.read(), "response held under backpressure");
            check(sn_result.read().to_uint64() == expected &&
                      sn_fflags.read().to_uint() == flags,
                  "response stable under backpressure");
        }
        sn_valid.write(true);
        settle();
        step();
        check(s1_ready.read() && !busy.read() && !sn_ready.read(), "return to idle");
        s1_valid.write(false);
        sn_valid.write(false);
        settle();
        ++transactions;
        cycles += latency + 4;
    }

    static unsigned enc(unsigned op, unsigned rm = 0, unsigned rs2 = 0, bool d = true) {
        return (op << 27) | (unsigned(d) << 25) | (rs2 << 20) | (rm << 12) | 0x53;
    }

    int directive(const std::string& path) {
        std::ifstream vectors(path);
        if (!vectors.good()) return -1;
        std::string line;
        unsigned loaded = 0;
        while (std::getline(vectors, line)) {
            std::istringstream row(line);
            std::string tag;
            row >> tag;
            if (tag != "VECTOR") continue;
            unsigned instruction, frm, flags, latency;
            uint64_t a, b, c, result;
            if (!(row >> std::hex >> instruction >> a >> b >> c >> frm >> result >> flags >>
                  latency))
                continue;
            run(instruction, a, b, c, result, flags, latency, frm);
            ++loaded;
        }
        if (loaded == 0) return -1;
        std::cout << "FPU: " << loaded << " VUL differential vectors PASS\n";
        return int(loaded);
    }

    void stimulus() {
        reset();
        constexpr uint64_t one = 0x3ff0000000000000ull, two = 0x4000000000000000ull;

        run(enc(0), one, two, 0, 0x4008000000000000ull, 0, 31);
        run(enc(1), two, one, 0, one, 0, 31);
        run(enc(1, 2), one, one, 0, 0x8000000000000000ull, 0, 31);
        run(enc(1, 3), one, one, 0, 0, 0, 31);
        run(enc(0, 2), 0, 0x8000000000000000ull, 0, 0x8000000000000000ull, 0, 21);
        run(enc(2), two, two, 0, 0x4010000000000000ull, 0, 86);
        run(enc(3), one, two, 0, 0x3fe0000000000000ull, 0, 87);
        run(enc(11), 0x4010000000000000ull, 0, 0, two, 0, 87);
        run(enc(11), two, 0, 0, 0x3ff6a09e667f3bcdull, 1, 87);
        run(enc(3), one, 0, 0, 0x7ff0000000000000ull, 8, 22);
        run(enc(11), 0xfff8000000000000ull, 0, 0, 0x7ff8000000000000ull, 0, 22);
        run(enc(11), 0xbff0000000000000ull, 0, 0, 0x7ff8000000000000ull, 16, 22);
        run(enc(11), 0x8000000000000000ull, 0, 0, 0x8000000000000000ull, 0, 22);
        run(enc(4), one, 0x8000000000000000ull, 0, 0xbff0000000000000ull, 0, 20);
        run(enc(5), one, two, 0, one, 0, 20);
        run(enc(20, 1), one, two, 0, 1, 0, 20);
        run(enc(28, 1), one, 0, 0, 64, 0, 20);
        run(enc(30, 0, 0, false), 0x1234, 0, 0, 0xffffffff00001234ull, 0, 20);
        run(enc(26), 2, 0, 0, two, 0, 21);
        run(enc(24), two, 0, 0, 2, 0, 26);
        run(enc(8, 0, 0, true), 0xffffffff3f800000ull, 0, 0, one, 0, 21);
        run(enc(8, 0, 1, false), one, 0, 0, 0xffffffff3f800000ull, 0, 21);
        for (unsigned opcode : {0x43u, 0x47u, 0x4bu, 0x4fu}) {
            const uint64_t v = opcode == 0x43 ? 0x4014000000000000ull
                                : opcode == 0x47 ? 0x4008000000000000ull
                                : opcode == 0x4b ? 0xc008000000000000ull
                                                 : 0xc014000000000000ull;
            run((1u << 25) | opcode, two, two, one, v, 0, 98);
        }
        run(enc(0, 7), one, 0x3ca0000000000000ull, 0, one + 1, 1, 31, 3);
        run(enc(0, 7), one, 0x3ca0000000000000ull, 0, one, 1, 31, 255);
        run(enc(3, 0, 0, false), 0xffffffff3f800000ull, 0xffffffff40000000ull, 0,
            0xffffffff3f000000ull, 0, 87);

        // Reset during a finite iteration must discard the pending response.
        s1_valid.write(true);
        s1_inst.write(enc(3));
        s1_rs1.write(one);
        s1_rs2.write(two);
        settle();
        step();
        step();
        rstn.write(false);
        settle();
        step();
        rstn.write(true);
        s1_valid.write(false);
        settle();
        run(enc(2), one, two, 0, two, 0, 86);

        std::cout << "FPU: " << transactions
                  << " directed transactions, exact latency/backpressure/reset PASS\n";

        const std::string path = vector_path();
        if (path.empty()) {
            std::cout << "FPU: no vector file supplied, differential vectors skipped\n";
        } else if (directive(path) < 0) {
            std::cerr << "could not read FPU vectors from " << path << '\n';
            std::exit(1);
        }
        std::cout << "FPU: total " << transactions << " transactions, " << cycles << " cycles\n";
        sc_core::sc_stop();
    }

    std::string vector_path() const {
        if (!vectors.empty()) return vectors;
        return {};
    }

    std::string vectors;
};

int sc_main(int argc, char** argv) {
    sc_core::sc_set_time_resolution(1, sc_core::SC_NS);
    FPU_TB tb("tb");
    if (argc > 1) {
        tb.vectors = argv[1];
    } else {
        const char* env = std::getenv("FPU_VECTORS");
        if (env) tb.vectors = env;
    }
    sc_core::sc_start();
    return 0;
}
