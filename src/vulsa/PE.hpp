#pragma once

#include <defhelper.hpp>
#include "header.hpp"

// Output-stationary systolic PE for 4x4 Int8 matrix multiplication with a
// local 16-bit accumulator.  Left/top inputs are captured into registers on
// the transaction cycle; the following cycle the PE performs the
// single-cycle multiply-accumulate and simultaneously forwards both
// registered operands right/down.  The left-side opcode selects the
// accumulate behaviour: 1 accum adds the product, 2 first overwrites the
// accumulator with the product, 3 last accumulates and raises the one-shot
// out_valid flag so the post-round accumulator is exposed by the out_view
// query on the next cycle.  Input registers are single-shot: they
// self-clear unless a new transaction lands on the same edge (service
// write on port 0 wins over the tick clear on port 1).
REGISTER_MUL(left_op, Int<2>, 2) { left_op = 0; }
REGISTER(left_data, Int<8>) { left_data = 0; }
REGISTER_MUL(top_valid, bool, 2) { top_valid = false; }
REGISTER(top_data, Int<8>) { top_data = 0; }
REGISTER(acc, Int<16>) { acc = 0; }
REGISTER(out_valid, bool) { out_valid = false; }

REQUEST(right_out, ARG(Int<2>) op, ARG(Int<8>) data);
REQUEST(down_out, ARG(bool) valid, ARG(Int<8>) data);

SERVICE(left_in, ARG(Int<2>) op, ARG(Int<8>) data) {
    left_op.setnext<0>(op);
    left_data.setnext(data);
}

SERVICE(top_in, ARG(bool) valid, ARG(Int<8>) data) {
    top_valid.setnext<0>(valid);
    top_data.setnext(data);
}

TICK_IMPL() {
    right_out(left_op.get(), left_data.get());
    down_out(top_valid.get(), top_data.get());

    bool out_next = false;
    if (left_op.get() != 0 && top_valid.get()) {
        Int<16> product = left_data.get() * top_data.get();
        if (left_op.get() == 2) {
            acc.setnext(product);
        } else {
            acc.setnext(acc.get() + product);
        }
        if (left_op.get() == 3) {
            out_next = true;
        }
    }
    out_valid.setnext(out_next);

    left_op.setnext<1>(0);
    top_valid.setnext<1>(false);
}

QUERY(acc_value, Int<16>) {
    return acc;
}

QUERY(out_view, OutView) {
    OutView view;
    view.valid = out_valid.get();
    view.data = acc.get();
    return view;
}
