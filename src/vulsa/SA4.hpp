#pragma once

#include <defhelper.hpp>
#include "header.hpp"

// 4x4 systolic array for Int8 x Int8 -> Int16 matrix multiplication.
// Row i of matrix A enters mesh[i][0] from the left, column j of matrix B
// enters mesh[0][j] from the top; PE[i][j] accumulates the A-row/B-column
// dot product.  The left feed carries a 2-bit opcode per lane (0 invalid,
// 1 accum, 2 first, 3 last) that rides with the data across the row, so
// every PE sees first/last markers for each output round; the caller
// supplies the standard systolic skew (element k of row i / column j of
// round r is presented at cycle i+4r+k / j+4r+k).
//
// Every cycle the tick gathers the PEs' out_view queries column by column:
// with skewed input at most one PE per column pulses, so the four valids
// are OR-reduced and the pulsing PE's accumulator is selected.  Each
// column's (out_valid, result) pair is emitted as one lane of the
// out_result request.  acc_grid remains as the raw debug snapshot.
CHILD_INSTANCE(PE, mesh, dims=[4, 4]);

// Left/top boundary feeds and result-side drain ports, aggregated per
// row/column through wildcard boundary connections.
USE_CHILD_SERVICE(mesh[*][0], left_in, mesh_left_in, ARG(Int<2>) op, ARG(Int<8>) data);
USE_CHILD_SERVICE(mesh[0][*], top_in, mesh_top_in, ARG(bool) valid, ARG(Int<8>) data);

// Single result request: valid[j]/data[j] is column j's gathered
// (out_valid, accumulator) pair, one transaction per cycle.
REQUEST(out_right, array=4, ARG(Int<2>) op, ARG(Int<8>) data);
REQUEST(out_down, array=4, ARG(bool) valid, ARG(Int<8>) data);
REQUEST(out_result, ARG(OutValid4) valid, ARG(OutData4) data);

// Right/down neighbour links; out-of-range destinations are ignored, and
// the boundary row/column is exported to the parent instead.
CONNECT_CR_CS(mesh[$][?], right_out, mesh[$][?+1], left_in);
CONNECT_CR_CS(mesh[$][?], down_out, mesh[$+1][?], top_in);
CONNECT_CR_R(mesh[*][3], right_out, out_right);
CONNECT_CR_R(mesh[3][*], down_out, out_down);

// One transaction per feed side; op[i]/valid[i]/data[i] corresponds to row
// i (left) or column i (top).
SERVICE(in_left, ARG(Op4) op, ARG(Data4) data) {
    mesh_left_in<0>(op[0], data[0]);
    mesh_left_in<1>(op[1], data[1]);
    mesh_left_in<2>(op[2], data[2]);
    mesh_left_in<3>(op[3], data[3]);
}

SERVICE(in_top, ARG(Valid4) valid, ARG(Data4) data) {
    mesh_top_in<0>(valid[0], data[0]);
    mesh_top_in<1>(valid[1], data[1]);
    mesh_top_in<2>(valid[2], data[2]);
    mesh_top_in<3>(valid[3], data[3]);
}

// Per-cycle result gather: column c's out pulse comes from whichever PE in
// that column registered a `last` one cycle ago.  All four columns are
// packed into one out_result transaction.
TICK_IMPL() {
    OutValid4 out_v;
    OutData4 out_d;

    OutView v00 = out_row0<0>();
    OutView v10 = out_row1<0>();
    OutView v20 = out_row2<0>();
    OutView v30 = out_row3<0>();
    out_v[0] = v00.valid || v10.valid || v20.valid || v30.valid;
    out_d[0] = v00.valid ? v00.data : (v10.valid ? v10.data : (v20.valid ? v20.data : v30.data));

    OutView v01 = out_row0<1>();
    OutView v11 = out_row1<1>();
    OutView v21 = out_row2<1>();
    OutView v31 = out_row3<1>();
    out_v[1] = v01.valid || v11.valid || v21.valid || v31.valid;
    out_d[1] = v01.valid ? v01.data : (v11.valid ? v11.data : (v21.valid ? v21.data : v31.data));

    OutView v02 = out_row0<2>();
    OutView v12 = out_row1<2>();
    OutView v22 = out_row2<2>();
    OutView v32 = out_row3<2>();
    out_v[2] = v02.valid || v12.valid || v22.valid || v32.valid;
    out_d[2] = v02.valid ? v02.data : (v12.valid ? v12.data : (v22.valid ? v22.data : v32.data));

    OutView v03 = out_row0<3>();
    OutView v13 = out_row1<3>();
    OutView v23 = out_row2<3>();
    OutView v33 = out_row3<3>();
    out_v[3] = v03.valid || v13.valid || v23.valid || v33.valid;
    out_d[3] = v03.valid ? v03.data : (v13.valid ? v13.data : (v23.valid ? v23.data : v33.data));

    out_result(out_v, out_d);
}

// Debug view: batch-forward every PE's local accumulator.  One wildcard
// dimension per USE_CHILD_QUERY, so the four rows are brought out
// separately and the query assembles the full 4x4 grid.
USE_CHILD_QUERY(mesh[0][*], acc_value, acc_row0, Int<16>);
USE_CHILD_QUERY(mesh[1][*], acc_value, acc_row1, Int<16>);
USE_CHILD_QUERY(mesh[2][*], acc_value, acc_row2, Int<16>);
USE_CHILD_QUERY(mesh[3][*], acc_value, acc_row3, Int<16>);

// Result view: per-PE out_valid pulses plus their current accumulators.
USE_CHILD_QUERY(mesh[0][*], out_view, out_row0, OutView);
USE_CHILD_QUERY(mesh[1][*], out_view, out_row1, OutView);
USE_CHILD_QUERY(mesh[2][*], out_view, out_row2, OutView);
USE_CHILD_QUERY(mesh[3][*], out_view, out_row3, OutView);

QUERY(acc_grid, AccGrid) {
    AccGrid snapshot;
    snapshot[0][0] = acc_row0<0>();
    snapshot[0][1] = acc_row0<1>();
    snapshot[0][2] = acc_row0<2>();
    snapshot[0][3] = acc_row0<3>();
    snapshot[1][0] = acc_row1<0>();
    snapshot[1][1] = acc_row1<1>();
    snapshot[1][2] = acc_row1<2>();
    snapshot[1][3] = acc_row1<3>();
    snapshot[2][0] = acc_row2<0>();
    snapshot[2][1] = acc_row2<1>();
    snapshot[2][2] = acc_row2<2>();
    snapshot[2][3] = acc_row2<3>();
    snapshot[3][0] = acc_row3<0>();
    snapshot[3][1] = acc_row3<1>();
    snapshot[3][2] = acc_row3<2>();
    snapshot[3][3] = acc_row3<3>();
    return snapshot;
}
