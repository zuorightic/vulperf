#include "VCore.h"
#include "verilated.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

// Python handles JSON; this driver handles only clock edges and memory.
// Input protocol uses decimal integers, with no third-party JSON dependency.
int main(int argc,char** argv) {
    try {
        Verilated::commandArgs(argc,argv);
        uint64_t goal,limit; unsigned wait_cycles,ninst,nmem,nwatch;
        if(!(std::cin>>goal>>limit>>wait_cycles>>ninst>>nmem>>nwatch) || ninst>4096 || limit==0)
            throw std::runtime_error("invalid test header");
        std::array<uint32_t,4096> imem; imem.fill(0x13);
        std::array<uint8_t,65536> mem{};
        for(unsigned i=0;i<ninst;i++) if(!(std::cin>>imem[i])) throw std::runtime_error("invalid instruction");
        for(unsigned i=0;i<nmem;i++) {
            uint64_t address,value;
            if(!(std::cin>>address>>value) || address>=mem.size() || value>255) throw std::runtime_error("invalid memory byte");
            mem[address]=uint8_t(value);
        }
        std::vector<uint64_t> watch(nwatch);
        for(auto& address:watch) if(!(std::cin>>address) || address>=mem.size()) throw std::runtime_error("invalid watch address");
        VCore t; t.clk=0; t.rstn=0; t.ifetch_inst=0x13; t.dmem_ready=0; t.dmem_rdata=0;
        t.eval(); t.clk=1; t.eval(); t.clk=0; t.eval(); t.rstn=1;
        unsigned waited=0; bool pending=false;
        uint64_t saved_addr=0,saved_data=0; unsigned saved_mask=0; bool saved_write=false;
        while(t.cycle_count<limit && t.instret_count<goal && !t.error_pending) {
            t.clk=0; t.eval();
            if(t.ifetch_valid && ((t.ifetch_addr&3) || t.ifetch_addr/4>=imem.size()))
                throw std::runtime_error("instruction address out of range/alignment");
            t.ifetch_inst=t.ifetch_addr/4<imem.size() ? imem[t.ifetch_addr/4] : 0x13;
            t.dmem_ready=0; t.dmem_rdata=0; t.eval();
            if(t.dmem_valid) {
                if((t.dmem_addr&7) || t.dmem_addr>mem.size()-8) throw std::runtime_error("data address out of range/alignment");
                if(pending && (saved_addr!=t.dmem_addr || saved_data!=t.dmem_wdata || saved_mask!=t.dmem_wmask || saved_write!=bool(t.dmem_write)))
                    throw std::runtime_error("memory request changed under backpressure");
                saved_addr=t.dmem_addr; saved_data=t.dmem_wdata; saved_mask=t.dmem_wmask; saved_write=t.dmem_write;
                pending=true; t.dmem_ready=waited>=wait_cycles;
                for(unsigned lane=0;lane<8;lane++) t.dmem_rdata|=uint64_t(mem[t.dmem_addr+lane])<<(8*lane);
            } else {
                if(pending) throw std::runtime_error("memory request dropped under backpressure");
                waited=0;
            }
            t.eval();
            // Commit memory exactly once, on the same accepting edge as Core.
            if(t.dmem_valid && t.dmem_ready) {
                if(t.dmem_write) for(unsigned lane=0;lane<8;lane++)
                    if(t.dmem_wmask&(1u<<lane)) mem[t.dmem_addr+lane]=uint8_t(t.dmem_wdata>>(8*lane));
                pending=false; waited=0;
            } else if(t.dmem_valid) ++waited;
            t.clk=1; t.eval(); t.clk=0; t.eval();
        }
        std::cout<<"{\"cycles\":"<<t.cycle_count<<",\"instret\":"<<t.instret_count
            <<",\"fflags\":"<<unsigned(t.fflags)<<",\"frm\":"<<unsigned(t.frm)
            <<",\"error\":"<<unsigned(t.error_pending)<<",\"error_code\":"<<unsigned(t.error_code)
            <<",\"error_pc\":"<<t.error_pc<<",\"error_inst\":"<<t.error_inst<<",\"error_value\":"<<t.error_value
            <<",\"predictions\":"<<t.prediction_count<<",\"mispredictions\":"<<t.misprediction_count
            <<",\"btb_hits\":"<<t.btb_hit_count<<",\"registers\":[";
        for(unsigned i=0;i<32;i++) std::cout<<(i?",":"")<<t.registers[i];
        std::cout<<"],\"float_registers\":[";
        for(unsigned i=0;i<32;i++) std::cout<<(i?",":"")<<t.float_registers[i];
        std::cout<<"],\"memory\":[";
        for(unsigned i=0;i<watch.size();i++) std::cout<<(i?",":"")<<unsigned(mem[watch[i]]);
        std::cout<<"]}\n"; t.final();
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
