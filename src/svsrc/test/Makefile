VERILATOR ?= verilator
ROOT := ..
OBJDIR := obj_dir
.PHONY: all mdu fpu fpu_differential lint clean
all: mdu fpu
fpu:
	mkdir -p $(OBJDIR)/fpu
	$(VERILATOR) --cc --exe --build --top-module FPU -Mdir $(OBJDIR)/fpu \
		-Wall -Wno-fatal $(ROOT)/core/FPU.sv $(ROOT)/core/FPDivSqrt.sv $(abspath test_fpu.cpp)
	./$(OBJDIR)/fpu/VFPU
fpu_differential: fpu
	../../vultools/vulsimgen -m ../../vulsrc/core/test/FPUMain.cpp -l ../../vultools/vullib -o $(OBJDIR)/fpu_reference -f
	cd $(OBJDIR)/fpu_reference && bash build.sh
	FPU_VECTORS=1 ./$(OBJDIR)/fpu_reference/FPUMain > $(OBJDIR)/fpu_vectors.txt
	./$(OBJDIR)/fpu/VFPU $(OBJDIR)/fpu_vectors.txt
mdu:
	$(VERILATOR) --cc --exe --build --top-module MDU -Mdir $(OBJDIR) \
		-Wall -Wno-fatal $(ROOT)/core/MDU.sv test_mdu.cpp
	./$(OBJDIR)/VMDU
lint:
	$(VERILATOR) --lint-only --top-module FPU -Wno-fatal $(ROOT)/core/FPU.sv $(ROOT)/core/FPDivSqrt.sv
	$(VERILATOR) --lint-only --top-module MDU -Wno-fatal $(ROOT)/core/MDU.sv
	$(VERILATOR) --lint-only --top-module BranchPredictor -Wno-fatal $(ROOT)/core/BranchPredictor.sv
clean:
	rm -rf $(OBJDIR)
