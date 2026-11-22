# SystemC CoreMark driver for scsrc/core.
#
#   make            build obj_dir/coremark with the optimised flag set below
#   make run        run it with COREMARK_BIN (required)
#   make pgo        two-pass profile-guided build (see pgo.sh)
#   make compare    run SystemC and Verilator drivers and compare efficiency
#   make flags      print the compile configuration
#
# The defaults are the fastest set measured for this benchmark: clang++ when
# available, -O3 -DNDEBUG (Release, no debug info), -march=native, -flto.
# Disable them individually, e.g. `make NATIVE=0 LTO=0 CXX=g++`, or compare
# with identical Verilator flags via `compare.py --fair`.
SYSTEMC_HOME ?= /opt/systemc-3.0.2
# make predefines CXX=g++, so only replace it when the user did not choose one.
ifeq ($(origin CXX),default)
CXX := $(shell command -v clang++ >/dev/null 2>&1 && echo clang++ || echo g++)
endif
OPT ?= -O3 -DNDEBUG
NATIVE ?= 1
LTO ?= 1
CXXFLAGS ?= -std=c++17 $(OPT) \
	$(if $(filter 1,$(NATIVE)),-march=native -mtune=native) \
	$(if $(filter 1,$(LTO)),-flto) -fno-plt \
	-Wall -Wno-deprecated-declarations
ROOT := ..
# -isystem keeps SystemC's own headers out of -Wall/-Wnew warnings.
CPPFLAGS ?= -isystem $(SYSTEMC_HOME)/include -I$(ROOT)/core
LDLIBS := -L$(SYSTEMC_HOME)/lib -lsystemc -Wl,-rpath,$(SYSTEMC_HOME)/lib

OBJDIR := obj_dir
BIN := $(OBJDIR)/coremark
CORE := $(ROOT)/core/Core.h $(ROOT)/core/FPU.h $(ROOT)/core/FPDivSqrt.h \
	$(ROOT)/core/MDU.h $(ROOT)/core/BranchPredictor.h

.PHONY: all build run pgo compare flags clean
all: build

build: $(BIN)

$(BIN): main.cpp $(CORE) Makefile | $(OBJDIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) main.cpp -o $@ $(LDLIBS)

$(OBJDIR):
	mkdir -p $(OBJDIR)

run: build
	./$(BIN)

# Two-pass profile-guided optimisation; overwrites obj_dir/coremark.
pgo: | $(OBJDIR)
	OPT="$(OPT)" NATIVE="$(NATIVE)" LTO="$(LTO)" CXX="$(CXX)" bash pgo.sh

compare: build
	python3 compare.py

flags:
	@echo "CXX      = $(CXX)"
	@echo "CXXFLAGS = $(CXXFLAGS)"
	@echo "CPPFLAGS = $(CPPFLAGS)"

clean:
	rm -rf $(OBJDIR)
