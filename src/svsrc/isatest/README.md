# Handwritten SV Core ISA regression

From the repository root:

```bash
make -C svsrc/isatest test
make -C svsrc/isatest stress
make -C svsrc/isatest compare
```

Requires Verilator, a C++17 compiler, make, and Python 3.9+. `compare` also
requires the repository's `vultools/vulsimgen` and its C++ build dependencies.
No external Python packages or C++ JSON library are required.

- `test`: builds Core, executes all 132 `isatest/*.json` files and directed
  pipeline tests. Checks integer/floating registers, fflags, frm, retirement
  count, expected memory bytes, timeouts and error status.
- `stress`: runs the same ISA suite with three wait cycles per data-memory
  transaction. The C++ driver checks that blocked requests remain stable and
  commits stores only on a valid/ready handshake.
- `compare`: builds/runs the current VUL Core on the same JSON suite, then
  checks SV results and each test's final cycle/retirement counts against VUL.
  This is not an internal-signal lockstep test or a simulation speed benchmark.
- `lint`: checks all five SV modules.

The additional pipeline tests cover BTB/BHT training and loop exit, wrong-path
store suppression, load-use and stalled WB forwarding, illegal instructions,
misaligned load/store/jump, and invalid dynamic rounding modes. They run with
0, 1, 3 and 7 memory wait cycles. Every driver invocation resets a fresh Core.

To select tests or reuse a build:

```bash
python3 svsrc/isatest/run.py --no-build --filter 'f*.json'
python3 svsrc/isatest/run.py --tests isatest --memory-wait 7
python3 svsrc/isatest/run.py --no-build --vul-log /tmp/core_vul_isa.log
```

`--max-cycles` defaults to 20000 per test. A mismatch, timeout or model error
returns nonzero. Results and cycle counts are printed per test. Build artifacts
and VUL comparison logs live under `svsrc/isatest/obj_dir`.

## Core interface and timing

`svsrc/core/Core.sv` is manually written; it does not instantiate generated RTL.
Only `RESET_PC` is parameterized. The dynamic 64-entry BTB/two-bit predictor is
always enabled. Child modules are BranchPredictor, MDU and FPU; FPU contains
FPDivSqrt.

- `ifetch_valid/ifetch_addr/ifetch_inst`: combinational instruction request and
  response, no ready signal, matching the VUL `ifetch` service.
- `dmem_valid/dmem_ready`: same-cycle transaction completion. Addresses are
  aligned to 8 bytes; `dmem_wmask` selects little-endian byte lanes. Read data
  must be valid on the accepting rising edge. Loads are extended/NaN-boxed in MEM.
- `rstn`: active-low reset; assert across a rising clock edge to reset all
  modules (some existing child modules also implement asynchronous reset).
- Debug outputs expose architectural register files, CSR state, pipeline
  occupancy, busy state, counters, and the WB error context. `error_pending`
  is a report, not a trap handler or an automatic permanent halt. The test
  driver stops before advancing when an error reaches WB, as the VUL runner does.

IF/ID, ID/EX, EX/MEM and MEM/WB are separate clocked registers. EX resolves and
trains branches; a misprediction kills IF/ID and ID/EX and suppresses that
cycle's fetch. Integer/FP EX and WB bypasses and ID WB bypasses follow VUL.
Load-use introduces a bubble. MDU/FPU keep the instruction in EX until output
handshake; MEM backpressure holds younger stages while WB may retire.

Zero-wait memory reproduces all 132 VUL ISA test cycle counts. There is one
intentional correctness difference in the stalled path: SV captures forwarded
operands into held ID/EX registers so a retiring WB producer is not lost during
a multi-cycle MEM stall. The current VUL Core holds the original operand values
unchanged in that case. Thus this implementation does **not** claim full
cycle/behavior equivalence with that VUL corner case. VUL source is unmodified.
