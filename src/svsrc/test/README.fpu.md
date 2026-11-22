# Unified FPU regression

Run `make -C svsrc/test fpu` for directed tests, or
`make -C svsrc/test fpu_differential` to additionally build the current VUL
simulator and compare its 1366 transaction vectors against handwritten SV.
The reference test checks its own expected values before exporting actual
results, flags and latency through the optional `FPU_VECTORS` environment flag.
This is transaction/response-timing differential testing, not internal-signal
lockstep or a comparison against generated RTL.

Only FPU.sv and FPDivSqrt.sv are needed. All decode, operation-specific
computation and rounding functions are local to FPU.sv. There are no other FPU
child modules. The old standalone arithmetic test targets have been replaced
by the unified top-level regression.

| Edge (acceptance = 1) | Ordinary/special case | Finite divide/sqrt |
| --- | --- | --- |
| 1 | Register unpacked operands and controls | Same |
| 2 | Register unrounded computation or direct result | Start child |
| 3 | Shared packer registers response | First iteration |
| 3–66 | Hold response until consumed | 64 iterations |
| 67 | — | Register child magnitude/scale |
| 68 | — | Shared packer registers response |

Response availability is after edge 3 or 68; earliest consumption is edge 4
or 69. Input remains not-ready in the response consumption cycle. Integer,
bitwise and special results bypass floating-point packing but traverse the
same registers. Float-to-integer rounding occurs in the compute stage, as in
the VUL reference.

Tests check exact response availability, results and flags, changed input pins
while busy, input rejection during response consumption, three cycles of output
backpressure, and reset during division. The VUL vectors cover arithmetic,
conversions, all FMA signs, rounding modes, subnormals, NaN boxing and exceptional
values. The SV is manually implemented, not generated using vulrtlgen.

`make -C svsrc/test lint` checks FPU, MDU and BranchPredictor.
