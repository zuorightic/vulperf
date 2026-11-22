#include "VFPU.h"
#include "verilated.h"
#include <cstdlib>
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
static void check(bool ok) { if(!ok) { std::cerr<<"FPU assertion failed\n";std::exit(1); } }
static void tick(VFPU& t) {t.clk=0;t.eval();t.clk=1;t.eval();t.clk=0;t.eval();}
static unsigned count;
static void run(VFPU& t,unsigned inst,uint64_t a,uint64_t b,uint64_t c,uint64_t expected,
                unsigned flags=0,unsigned latency=3,unsigned frm=0) {
    check(t.s1_ready && !t.busy);
    t.s1_valid=1;t.sn_valid=0;t.s1_inst=inst;t.s1_rs1=a;t.s1_rs2=b;t.s1_rs3=c;t.s1_frm=frm;
    tick(t);
    // Continuously offer a different request: busy must reject it, including response edge.
    t.s1_inst=0;t.s1_rs1=0;t.s1_rs2=0;t.s1_rs3=0;t.s1_frm=0;
    for(unsigned age=1;age<latency;++age) {check(!t.sn_ready && !t.s1_ready && t.busy);tick(t);}
    check(t.sn_ready && !t.s1_ready && t.busy);
    if(t.sn_result!=expected || t.sn_fflags!=flags) {
        std::cerr<<"inst "<<std::hex<<inst<<" got "<<t.sn_result<<"/"<<unsigned(t.sn_fflags)
                 <<" expected "<<expected<<"/"<<flags<<'\n';std::exit(1);
    }
    for(int i=0;i<3;++i) {tick(t);check(t.sn_ready && t.sn_result==expected && t.sn_fflags==flags && !t.s1_ready);}
    t.sn_valid=1;tick(t);check(t.s1_ready && !t.busy && !t.sn_ready);
    t.s1_valid=0;t.sn_valid=0;++count;
}
int main(int argc,char**argv) {
    Verilated::commandArgs(argc,argv);VFPU t;
    t.rstn=0;t.s1_valid=0;t.sn_valid=0;tick(t);t.rstn=1;
    constexpr uint64_t one=0x3ff0000000000000ULL,two=0x4000000000000000ULL;
    auto inst=[](unsigned op,unsigned rm=0,unsigned rs2=0,bool d=true){return (op<<27)|(unsigned(d)<<25)|(rs2<<20)|(rm<<12)|0x53;};
    run(t,inst(0),one,two,0,0x4008000000000000ULL);
    run(t,inst(1),two,one,0,one);
    run(t,inst(1,2),one,one,0,0x8000000000000000ULL);
    run(t,inst(1,3),one,one,0,0);
    run(t,inst(0,2),0,0x8000000000000000ULL,0,0x8000000000000000ULL);
    run(t,inst(2),two,two,0,0x4010000000000000ULL);
    run(t,inst(3),one,two,0,0x3fe0000000000000ULL,0,68);
    run(t,inst(11),0x4010000000000000ULL,0,0,two,0,68);
    run(t,inst(11),two,0,0,0x3ff6a09e667f3bcdULL,1,68);
    run(t,inst(3),one,0,0,0x7ff0000000000000ULL,8);
    run(t,inst(11),0xfff8000000000000ULL,0,0,0x7ff8000000000000ULL);
    run(t,inst(11),0xbff0000000000000ULL,0,0,0x7ff8000000000000ULL,16);
    run(t,inst(11),0x8000000000000000ULL,0,0,0x8000000000000000ULL);
    run(t,inst(4),one,0x8000000000000000ULL,0,0xbff0000000000000ULL);
    run(t,inst(5),one,two,0,one);
    run(t,inst(20,1),one,two,0,1);
    run(t,inst(28,1),one,0,0,64);
    run(t,inst(30,0,0,false),0x1234,0,0,0xffffffff00001234ULL);
    run(t,inst(26),2,0,0,two);
    run(t,inst(24),two,0,0,2);
    run(t,inst(8,0,0,true),0xffffffff3f800000ULL,0,0,one);
    run(t,inst(8,0,1,false),one,0,0,0xffffffff3f800000ULL);
    for(unsigned opcode: {0x43U,0x47U,0x4bU,0x4fU}) {
        uint64_t v=opcode==0x43?0x4014000000000000ULL:opcode==0x47?0x4008000000000000ULL:
                   opcode==0x4b?0xc008000000000000ULL:0xc014000000000000ULL;
        run(t,(1U<<25)|opcode,two,two,one,v);
    }
    run(t,inst(0,7),one,0x3ca0000000000000ULL,0,one+1,1,3,3);
    run(t,inst(0,7),one,0x3ca0000000000000ULL,0,one,1,3,255);
    run(t,inst(3,0,0,false),0xffffffff3f800000ULL,0xffffffff40000000ULL,0,0xffffffff3f000000ULL,0,68);
    // Reset during a finite iteration must discard the pending response.
    t.s1_valid=1;t.s1_inst=inst(3);t.s1_rs1=one;t.s1_rs2=two;tick(t);tick(t);
    t.rstn=0;tick(t);t.rstn=1;t.s1_valid=0;
    run(t,inst(2),one,two,0,two);
    if (argc>1) {
        std::ifstream vectors(argv[1]); check(vectors.good());
        std::string line; unsigned loaded=0;
        while (std::getline(vectors,line)) {
            std::istringstream row(line); std::string tag; row>>tag;
            if (tag!="VECTOR") continue;
            unsigned instruction,frm,flags,latency; uint64_t a,b,c,result;
            check(bool(row>>std::hex>>instruction>>a>>b>>c>>frm>>result>>flags>>latency));
            run(t,instruction,a,b,c,result,flags,latency,frm); ++loaded;
        }
        check(loaded>=1366);
        std::cout<<"VUL differential vectors: "<<loaded<<" PASS\n";
    }
    std::cout<<"FPU: "<<count<<" transactions, exact latency/backpressure/reset PASS\n";
}
