VERILATOR ?= verilator
JOBS ?= 2
GEN := ../generated/core
RTL := $(GEN)/Core.sv $(GEN)/BranchPredictor.sv $(GEN)/MDU.sv $(GEN)/FPU.sv $(GEN)/FPUArithmetic.sv $(GEN)/FPDivSqrt.sv
.PHONY: all build coremark run clean
all: build
build coremark: obj_dir/coremark
obj_dir/coremark: main.cpp $(RTL) Makefile
	$(VERILATOR) --cc --exe --build -j $(JOBS) --top-module Core -Mdir obj_dir \
		-Wno-fatal -CFLAGS '-O3 -std=c++17' $(RTL) $(abspath main.cpp) -o coremark
run: build
	./obj_dir/coremark
clean:
	rm -rf obj_dir
