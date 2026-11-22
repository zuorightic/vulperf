# Verilator build + functional verification for the aes1 AES-128 unit.
VERILATOR ?= verilator
TB        := tb_aes1.cpp
TB_AES2   := tb_aes2.cpp

.PHONY: all run run-aes2 lint lint-aes2 clean

all: run

obj_dir/Vaes1: aes1.sv $(TB)
	$(VERILATOR) --cc --exe --build -O3 -Wall -Wno-fatal \
		--top-module aes1 aes1.sv $(TB) -o Vaes1

run: obj_dir/Vaes1
	./obj_dir/Vaes1

obj_dir_aes2/Vaes2: aes2.sv $(TB_AES2)
	$(VERILATOR) --cc --exe --build -O3 -Wall -Wno-fatal \
		--Mdir obj_dir_aes2 --top-module aes2 aes2.sv $(TB_AES2) -o Vaes2

run-aes2: obj_dir_aes2/Vaes2
	./obj_dir_aes2/Vaes2

lint:
	$(VERILATOR) --lint-only -Wall --top-module aes1 aes1.sv

lint-aes2:
	$(VERILATOR) --lint-only -Wall --top-module aes2 aes2.sv

clean:
	rm -rf obj_dir obj_dir_aes2
