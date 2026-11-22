# PyMTL BranchPredictor

`BranchPredictor.py` is a synthesizable PyMTL implementation of
`svsrc/core/BranchPredictor.sv`. It is a 64-entry direct-mapped branch target
buffer: tag and target storage, valid and conditional bits, plus one two-bit
saturating counter per entry. The wording “integer multiplier/divider” in the
request conflicts with the referenced source module; this directory implements
the referenced branch predictor.

The component ports match the RTL ports other than PyMTL's unused implicit
`reset` port. Use `rstn`. The generated `BranchPredictor.v` removes that extra
port and has the exact original port names, directions and widths, including
the `ENABLE_DYNAMIC` SystemVerilog parameter.

The update block uses 64 fixed state elements and one clocked update. Lookup is
combinational from the pre-update BTB state. A valid matching tag predicts the
stored target for unconditional branches, or when the conditional counter is
weakly/strongly taken (`>=2`); otherwise it predicts `predict_pc + 4`.
Training writes exactly one indexed entry and adjusts only a matching,
conditional-to-conditional entry's counter. Statistics consume the explicit
`update_predicted_*` inputs, as in the reference RTL.

```sh
python3 pysrc/core/BranchPredictor/translate.py --output-dir /tmp/pymtl-bp-rtl
python3 pysrc/core/BranchPredictor/test_branch_predictor.py --output-dir /tmp/pymtl-bp-test
```

The test covers allocation, weak/strong counter transitions, target retention,
direct-mapped collisions, prediction/misprediction/hit counts, both values of
`ENABLE_DYNAMIC`, random updates and lookups, and reset. It compares native
PyMTL, generated RTL and the original RTL after every one of 6,010 dynamic and
6,003 static cycles. It also checks the generated RTL's asynchronous low-active
reset assertion at both clock levels against the original RTL.

PyMTL `update_ff` itself is clock-edge based. `translate.py` changes only the
generated predictor register block sensitivity from `posedge clk` to
`posedge clk or negedge rstn`, preserving the original exported RTL reset
contract. The state updates and reset values remain generated from PyMTL.
