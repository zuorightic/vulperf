# SystemC unit tests for scsrc/core.
#
#   make               build every test binary
#   make test          build and run the MDU / FDU / FPU unit tests
#   make fpu-vectors   additionally replay the 1366 VUL FPU vectors
# ISA-level verification (JSON cases, VIP style driver, differential run
# against the SystemVerilog core) lives in ../isatest.
SYSTEMC_HOME ?= /opt/systemc-3.0.2
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wno-deprecated-declarations
CPPFLAGS ?= -isystem $(SYSTEMC_HOME)/include -I../core
LDLIBS := -L$(SYSTEMC_HOME)/lib -lsystemc -Wl,-rpath,$(SYSTEMC_HOME)/lib

OBJDIR := obj_dir
VECTORS ?= ../../svsrc/test/obj_dir/fpu_vectors.txt
BINS := $(OBJDIR)/test_mdu $(OBJDIR)/test_fdu $(OBJDIR)/test_fpu

.PHONY: all test mdu fdu fpu fpu-vectors clean
all: $(BINS)

$(OBJDIR):
	mkdir -p $(OBJDIR)

$(OBJDIR)/test_mdu: test_mdu.cpp ../core/MDU.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $< -o $@ $(LDLIBS)

$(OBJDIR)/test_fdu: test_fdu.cpp ../core/FPDivSqrt.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $< -o $@ $(LDLIBS)

$(OBJDIR)/test_fpu: test_fpu.cpp ../core/FPU.h ../core/FPDivSqrt.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) $< -o $@ $(LDLIBS)

mdu: $(OBJDIR)/test_mdu
	./$(OBJDIR)/test_mdu

fdu: $(OBJDIR)/test_fdu
	./$(OBJDIR)/test_fdu

fpu: $(OBJDIR)/test_fpu
	./$(OBJDIR)/test_fpu

# Requires the vector file produced by `make -C svsrc/test fpu_differential`.
fpu-vectors: $(OBJDIR)/test_fpu
	./$(OBJDIR)/test_fpu $(VECTORS)

test: mdu fdu fpu

clean:
	rm -rf $(OBJDIR)
