# SystemC ISA functional regression for scsrc/core.
#
#   make            build the SystemC ISA driver
#   make test       run all isatest/*.json cases plus directed pipeline tests
#   make stress     same suite with three wait cycles per data transaction
#   make compare    differential run against the Verilator SV core
SYSTEMC_HOME ?= /opt/systemc-3.0.2
CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wno-deprecated-declarations
ROOT := ..
CPPFLAGS ?= -isystem $(SYSTEMC_HOME)/include -I$(ROOT)/core
LDLIBS := -L$(SYSTEMC_HOME)/lib -lsystemc -Wl,-rpath,$(SYSTEMC_HOME)/lib

OBJDIR := obj_dir
BIN := $(OBJDIR)/core_isa
# Verilator build of svsrc/isatest, built with `make -C svsrc/isatest build`.
REFERENCE ?= ../../svsrc/isatest/obj_dir/VCore

.PHONY: all build test stress compare clean
all: build

build: $(BIN)

$(BIN): main.cpp $(ROOT)/core/Core.h $(ROOT)/core/FPU.h $(ROOT)/core/FPDivSqrt.h \
		$(ROOT)/core/MDU.h $(ROOT)/core/BranchPredictor.h | $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) main.cpp -o $@ $(LDLIBS)

$(OBJDIR):
	mkdir -p $(OBJDIR)

test: build
	python3 run.py --no-build
	python3 test_pipeline.py

stress: build
	python3 run.py --no-build --memory-wait 3
	python3 test_pipeline.py

compare: build
	python3 run.py --no-build --compare-core $(REFERENCE)
	python3 run.py --no-build --memory-wait 3 --compare-core $(REFERENCE)
	python3 test_pipeline.py

clean:
	rm -rf $(OBJDIR)
