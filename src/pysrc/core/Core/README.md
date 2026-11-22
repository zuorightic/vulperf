# PyMTL RV64IMFD Core

`Core.py` is the cycle-accurate, synthesizable PyMTL counterpart of
`svsrc/core/Core.sv`. It keeps the reference port list, the five pipeline
stages, the same combinational fixed point (WB -> MEM -> EX -> ID -> IF) and
instantiates the existing PyMTL child modules `BranchPredictor`, `MDU` and
`FPU` with the reference wiring.

`common.py` carries the four packed structures of the reference
(`Decoded`, `IfId`, `IdEx`, `Result`) and the helper components that mirror the
reference's `automatic` functions: `InstructionDecode`, `Alu`, `Execute` and
`ForwardValue`. All logic lives in `@update` / `@update_ff` blocks, so the whole
hierarchy translates to synthesizable SystemVerilog.

## Interface

Same names, directions and widths as `Core.sv` (plus PyMTL's implicit `clk`,
which is the clock, and `reset`, which is unused and removed on translation).

| Signal | Dir | Width | Meaning |
| --- | --- | --- | --- |
| rstn | in | 1 | active-low synchronous reset |
| ifetch_valid / ifetch_addr | out | 1 / 64 | combinational instruction request |
| ifetch_inst | in | 32 | instruction returned in the same cycle |
| dmem_valid / dmem_write | out | 1 | same-cycle data transaction |
| dmem_addr / dmem_wdata / dmem_wmask | out | 64 / 64 / 8 | aligned address, store data, byte enables |
| dmem_ready / dmem_rdata | in | 1 / 64 | transaction completion and read data |
| cycle_count / instret_count | out | 64 | cycles since reset, retired instructions |
| next_fetch_pc | out | 64 | current fetch PC |
| registers / float_registers | out | 64 x 32 | architectural register files |
| fflags / frm | out | 5 / 3 | FP exception flags and rounding mode |
| pipeline_valid | out | 4 | {WB, MEM, EX, ID} occupancy |
| muldiv_busy / fpu_busy / muldiv_remaining | out | 1 / 1 / 6 | unit status |
| error_pending / error_code / error_pc / error_value / error_inst | out | 1 / 3 / 64 / 64 / 32 | WB error context |
| prediction_count / misprediction_count / btb_hit_count | out | 64 | branch predictor statistics |

`construct(reset_pc=...)` is the counterpart of the reference's `RESET_PC`
parameter; the value is baked into the reset branch and defaults to 0.

## Implementation notes

* IF/ID, ID/EX, EX/MEM and MEM/WB are separate clocked registers; the
  combinational block walks WB -> MEM -> EX -> ID -> IF exactly like the
  reference `always_comb`, including the load-use bubble, the EX/WB and ID/WB
  bypasses, the MEM backpressure path (WB still retires and its bypass values
  are captured before the producer leaves the pipeline) and the redirect/flush.
* MDU and FPU stay occupied for as many cycles as the reference: the EX stage
  holds the instruction until the unit's `sn_ready`, then takes its result and
  frees ID. Branch resolution and BTB/BHT training happen in EX.
* The register files are 32 state elements with dynamic indexing, exactly like
  the reference arrays; `registers` and `float_registers` are exported as
  unpacked-array ports (`output logic [63:0] registers [0:31]`), so the
  unmodified `svsrc/isatest/main.cpp` driver can read them.
* RV64M/FD CSR access (`frcsr`/`fscsr`/`frrm`/`fsrm`/`frflags`/`fsflags`) uses
  the same `forwarded_fflags`/`forwarded_frm` bypass and write-enable rules.
  Illegal instructions, misaligned loads/stores and misaligned jumps reach WB
  as error context instead of traps.
* `InstructionDecode` is named differently from the FPU's internal `Decode`
  helper on purpose: PyMTL derives hierarchical module names from the class
  name, so two different `Decode` classes would collide in the generated file.

## Generation and verification

```sh
python3 pysrc/core/Core/translate.py --output-dir /tmp/pymtl-core-rtl
python3 pysrc/core/Core/test_core.py --output-dir /tmp/pymtl-core-test
python3 pysrc/core/Core/test_core.py --output-dir /tmp/pymtl-core-test --no-build \
    --memory-wait 3 --filter 'f*.json'
```

`translate.py` emits `Core.v` containing the whole hierarchy. Like the sibling
scripts it removes PyMTL's unused implicit `reset` port (tying it low for the
child instances), and restores the asynchronous low-active reset sensitivity of
the translated `BranchPredictor` and `FPDivSqrt`, whose reference RTL asserts
reset on the falling edge.

`test_core.py` runs every case three ways and requires identical results field
for field (cycle count, retirement count, integer/floating registers,
fflags/frm, error context, predictor counters and watched memory bytes):

1. native PyMTL simulation with a testbench that mirrors the reference driver's
   memory model and `valid`/`ready` handshake,
2. the generated SystemVerilog, built with Verilator together with the
   unmodified `svsrc/isatest/main.cpp` driver,
3. the handwritten `svsrc/core/Core.sv`, built the same way.

Verified on Python 3.12.9, PyMTL3 3.1.17, Verilator 5.040:

* all 132 `isatest/*.json` cases plus 9 directed pipeline cases
  (predictor training/flush, load-use and stalled-WB forwarding, illegal
  instruction, misaligned load/store/jump, invalid dynamic rounding mode and a
  backward JAL that exercises bit 20 of the jump immediate) pass with memory
  wait cycles 0, 3 and 7: 141/141 in each configuration, tri-way identical;
* the directed loop case reproduces the reference's exact `cycles=43` and
  predictor triple `10/3/9`.

`verilator --lint-only --top-module Core` on the generated `Core.v` reports no
latch and no combinational-loop diagnostics (the build suppresses only the
translator's loop-index `WIDTHEXPAND` notes and the file-name/module-name
mismatch, as the sibling modules do). Gate-level synthesis has not been run.
