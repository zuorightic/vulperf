VERILATOR ?= verilator
JOBS ?= 2
RTL := ../core/Core.sv ../core/BranchPredictor.sv ../core/MDU.sv ../core/FPU.sv ../core/FPDivSqrt.sv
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
