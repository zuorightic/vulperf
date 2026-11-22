#pragma once

#include <defhelper.hpp>

// One 4-lane feed beat: index i carries the element of row i (left feed)
// or column i (top feed) of the 4x4 systolic array.
// Left-side opcode carried instead of a plain valid bit:
//   0 invalid, 1 accum (normal accumulate), 2 first (overwrite acc with
//   this product), 3 last (accumulate normally, then expose acc through
//   the PE output query on the following cycle).
ALIAS_ARRAY1(Op4, Int<2>, 4);
ALIAS_ARRAY1(Valid4, bool, 4);
ALIAS_ARRAY1(Data4, Int<8>, 4);

// One 4-lane result beat: index j carries column j's (out_valid, result)
// pair gathered by the array tick.
ALIAS_ARRAY1(OutValid4, bool, 4);
ALIAS_ARRAY1(OutData4, Int<16>, 4);

// 8-lane and 16-lane beats for the SA8 / SA16 arrays.
ALIAS_ARRAY1(Op8, Int<2>, 8);
ALIAS_ARRAY1(Valid8, bool, 8);
ALIAS_ARRAY1(Data8, Int<8>, 8);
ALIAS_ARRAY1(OutValid8, bool, 8);
ALIAS_ARRAY1(OutData8, Int<16>, 8);
ALIAS_ARRAY2(AccGrid8, Int<16>, 8, 8);

ALIAS_ARRAY1(Op16, Int<2>, 16);
ALIAS_ARRAY1(Valid16, bool, 16);
ALIAS_ARRAY1(Data16, Int<8>, 16);
ALIAS_ARRAY1(OutValid16, bool, 16);
ALIAS_ARRAY1(OutData16, Int<16>, 16);
ALIAS_ARRAY2(AccGrid16, Int<16>, 16, 16);

// PE output query view: one-cycle out_valid pulse plus the current
// 16-bit local accumulator value.
STRUCT(OutView) {
    bool valid;
    Int<16> data;
};

// Debug snapshot: 4x4 grid of the PEs' 16-bit local accumulators.
ALIAS_ARRAY2(AccGrid, Int<16>, 4, 4);
