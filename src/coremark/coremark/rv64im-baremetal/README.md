# RV64IM bare-metal CoreMark image

This port builds the unmodified official CoreMark algorithm sources as a freestanding RV64IM image intended for the simple simulation core in this workspace.

Properties:

- exactly 10 CoreMark iterations, using performance seeds `0, 0, 0x66`;
- no OS, privilege-level code, system calls, CSR access, interrupts, or startup runtime;
- no floating-point, atomic, compressed, or additional `Z*` extension instructions;
- no intermediate output: `ee_printf(...)` is compiled to a side-effect-free constant;
- static 2000-byte CoreMark data block;
- `_start` at address `0`, with local BSS clearing and a 128 KiB address-space stack top;
- completion is a 64-bit store of `0x434f52454d41524b` to `0x0000000010000000`;
- ELF, flat binary, linker map, `objdump` disassembly and `readelf` report are emitted under `build/`.

Build and inspect:

```sh
make -C rv64im-baremetal clean all
make -C rv64im-baremetal inspect
```

`all` runs `check_isa.py` after linking. The checker disassembles with aliases disabled, requires every decoded instruction to occupy four bytes, and rejects every mnemonic outside the RV64IM set implemented by the target core. The build also uses `-fno-delete-null-pointer-checks`, because address zero is a valid bare-metal code/data address here and must not be converted by GCC into an `EBREAK` trap path.

The flat binary is `rv64im-baremetal/build/coremark.bin`. Because the target core has separate instruction and data ports, a simulation loader should make the binary image visible to instruction fetches for executable addresses and to data reads for `.rodata`/`.data` addresses. BSS is explicitly cleared by `_start`.

This fixed ten-iteration image is useful for deterministic simulation but does not satisfy CoreMark's official minimum ten-second reporting rule.

## Run with the VulCPP core

The workspace provides `vulsrc/CoreMarkMain.cpp`, which loads this flat binary into the separate instruction/data memory models, runs until the completion MMIO write, and reports simulated cycles per wall-clock second. File loading, memory initialization and reset are excluded from the timed region.

```sh
vultools/vulsimgen -m vulsrc/CoreMarkMain.cpp -l vultools/vullib \
  -o /tmp/rv64im_coremark_sim -f
bash /tmp/rv64im_coremark_sim/build.sh
COREMARK_BIN="$PWD/coremark/coremark/rv64im-baremetal/build/coremark.bin" \
  /tmp/rv64im_coremark_sim/CoreMarkMain
```

For a branch-prediction A/B comparison, generate the same Main against the two interface-compatible wrappers and build both with the generated O3 release script:

```sh
vultools/vulsimgen -m vulsrc/CoreMarkMain.cpp \
  -t vulsrc/core/CoreDynamic.hpp -l vultools/vullib \
  -o /tmp/coremark_bp_dynamic -f
vultools/vulsimgen -m vulsrc/CoreMarkMain.cpp \
  -t vulsrc/core/CoreStatic.hpp -l vultools/vullib \
  -o /tmp/coremark_bp_static -f
bash /tmp/coremark_bp_dynamic/release.sh
bash /tmp/coremark_bp_static/release.sh
```

Successful output includes CPI, resolved control-flow count, mispredictions, BTB hits and prediction accuracy in addition to the cycle/host-time metrics.
