VERILATOR ?= verilator
CXX ?= g++
OBJDIR := obj_dir
SOURCES := ../core/Core.sv ../core/BranchPredictor.sv ../core/MDU.sv ../core/FPU.sv ../core/FPDivSqrt.sv
.PHONY: all build test stress compare lint clean
all: test
build:
	$(VERILATOR) --cc --exe --build --top-module Core -Mdir $(OBJDIR) \
		-Wall -Wno-fatal -CFLAGS '-std=c++17' $(SOURCES) $(abspath main.cpp)
test: build
	python3 run.py --no-build
	python3 test_pipeline.py
stress: build
	python3 run.py --no-build --memory-wait 3
	python3 test_pipeline.py
compare: build
	../../vultools/vulsimgen -m ../../vulsrc/Main.cpp -l ../../vultools/vullib -o $(OBJDIR)/vul_reference -f
	cd $(OBJDIR)/vul_reference && bash build.sh
	ISATEST_DIR=$(abspath ../../isatest) ./$(OBJDIR)/vul_reference/Main > $(OBJDIR)/vul_reference.log
	python3 run.py --no-build --vul-log $(OBJDIR)/vul_reference.log
lint:
	$(VERILATOR) --lint-only --top-module Core -Wall -Wno-fatal $(SOURCES)
clean:
	rm -rf obj_dir
