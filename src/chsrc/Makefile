SBT ?= sbt
VERILATOR ?= verilator

.PHONY: all compile rtl rtl-mdu rtl-fpu rtl-core lint lint-mdu lint-fpu lint-core test test-mdu test-fpu test-core test-isa stress-isa versions
all: test
compile:
	$(SBT) -batch compile
rtl:
	$(SBT) -batch 'runMain rv64.Generate --target-dir generated'
rtl-mdu:
	$(SBT) -batch 'runMain rv64.GenerateMDU --target-dir generated/mdu'
rtl-fpu:
	$(SBT) -batch 'runMain rv64.GenerateFPU --target-dir generated/fpu'
rtl-core:
	$(SBT) -batch 'runMain rv64.GenerateCore --target-dir generated/core'
lint: rtl
	$(VERILATOR) --lint-only -Wall --top-module Smoke generated/Smoke.sv
lint-mdu: rtl-mdu
	# div's upper two quotient bits and remainder carry are intentionally
	# consumed only by the combinational final two-bit group.
	$(VERILATOR) --lint-only -Wall -Wno-UNUSEDSIGNAL --top-module MDU generated/mdu/MDU.sv
lint-fpu: rtl-fpu
	$(VERILATOR) --lint-only -Wall -Wno-fatal --top-module FPU generated/fpu/FPU.sv generated/fpu/FPUArithmetic.sv generated/fpu/FPDivSqrt.sv
lint-core: rtl-core
	$(VERILATOR) --lint-only -Wall -Wno-fatal --top-module Core generated/core/Core.sv generated/core/MDU.sv generated/core/FPU.sv generated/core/FPUArithmetic.sv generated/core/FPDivSqrt.sv generated/core/BranchPredictor.sv
test: lint
	mkdir -p build/smoke
	$(VERILATOR) --cc --exe --build -Wall --top-module Smoke \
		-Mdir $(abspath build/smoke) generated/Smoke.sv $(abspath test/smoke.cpp)
	./build/smoke/VSmoke
test-mdu:
	$(SBT) -batch test
test-fpu:
	$(SBT) -batch 'testOnly rv64.FPUSpec rv64.FPDivSqrtSpec'
test-core:
	$(SBT) -batch 'testOnly rv64.BranchPredictorSpec rv64.CoreSpec'
test-isa:
	./isatest/run.sh
stress-isa:
	./isatest/run.sh --memory-wait 3
versions:
	java -version
	$(SBT) -batch 'show sbtVersion' 'show scalaVersion' 'show libraryDependencies'
	$(VERILATOR) --version
