#pragma once

#include <defhelper.hpp>
#include "header.hpp"

// 8x8 systolic array for Int8 x Int8 -> Int16 matrix multiplication,
// structurally identical to SA4 with the mesh dimension raised to 8.
// Row i of matrix A enters mesh[i][0] from the left, column j of matrix B
// enters mesh[0][j] from the top; PE[i][j] accumulates the A-row/B-column
// dot product.  The left feed carries a 2-bit opcode per lane (0 invalid,
// 1 accum, 2 first, 3 last) that rides with the data across the row, so
// every PE sees first/last markers for each output round; the caller
// supplies the standard systolic skew (element k of row i / column j of
// round r is presented at cycle i+4r+k / j+4r+k).
//
// Every cycle the tick gathers the PEs' out_view queries column by column:
// with skewed input at most one PE per column pulses, so the 8 valids are
// OR-reduced and the pulsing PE's accumulator is selected.  Each column's
// (out_valid, result) pair is packed into one lane of the single
// out_result transaction.  acc_grid remains as the raw debug snapshot.
CHILD_INSTANCE(PE, mesh, dims=[8, 8]);

// Left/top boundary feeds and result-side drain ports, aggregated per
// row/column through wildcard boundary connections.
USE_CHILD_SERVICE(mesh[*][0], left_in, mesh_left_in, ARG(Int<2>) op, ARG(Int<8>) data);
USE_CHILD_SERVICE(mesh[0][*], top_in, mesh_top_in, ARG(bool) valid, ARG(Int<8>) data);

REQUEST(out_right, array=8, ARG(Int<2>) op, ARG(Int<8>) data);
REQUEST(out_down, array=8, ARG(bool) valid, ARG(Int<8>) data);
REQUEST(out_result, ARG(OutValid8) valid, ARG(OutData8) data);

// Right/down neighbour links; out-of-range destinations are ignored, and
// the boundary row/column is exported to the parent instead.
CONNECT_CR_CS(mesh[$][?], right_out, mesh[$][?+1], left_in);
CONNECT_CR_CS(mesh[$][?], down_out, mesh[$+1][?], top_in);
CONNECT_CR_R(mesh[*][8-1], right_out, out_right);
CONNECT_CR_R(mesh[8-1][*], down_out, out_down);

// One transaction per feed side; op[i]/valid[i]/data[i] corresponds to row
// i (left) or column i (top).
SERVICE(in_left, ARG(Op8) op, ARG(Data8) data) {
    mesh_left_in<0>(op[0], data[0]);
    mesh_left_in<1>(op[1], data[1]);
    mesh_left_in<2>(op[2], data[2]);
    mesh_left_in<3>(op[3], data[3]);
    mesh_left_in<4>(op[4], data[4]);
    mesh_left_in<5>(op[5], data[5]);
    mesh_left_in<6>(op[6], data[6]);
    mesh_left_in<7>(op[7], data[7]);
}

SERVICE(in_top, ARG(Valid8) valid, ARG(Data8) data) {
    mesh_top_in<0>(valid[0], data[0]);
    mesh_top_in<1>(valid[1], data[1]);
    mesh_top_in<2>(valid[2], data[2]);
    mesh_top_in<3>(valid[3], data[3]);
    mesh_top_in<4>(valid[4], data[4]);
    mesh_top_in<5>(valid[5], data[5]);
    mesh_top_in<6>(valid[6], data[6]);
    mesh_top_in<7>(valid[7], data[7]);
}

// Per-cycle result gather: column c's out pulse comes from whichever PE in
// that column registered a `last` one cycle ago.  All 8 columns are
// packed into one out_result transaction.
TICK_IMPL() {
    OutValid8 out_v;
    OutData8 out_d;
    OutView v0_0 = out_row0<0>();
    OutView v1_0 = out_row1<0>();
    OutView v2_0 = out_row2<0>();
    OutView v3_0 = out_row3<0>();
    OutView v4_0 = out_row4<0>();
    OutView v5_0 = out_row5<0>();
    OutView v6_0 = out_row6<0>();
    OutView v7_0 = out_row7<0>();
    out_v[0] = v0_0.valid || v1_0.valid || v2_0.valid || v3_0.valid || v4_0.valid || v5_0.valid || v6_0.valid || v7_0.valid;
    out_d[0] = v0_0.valid ? v0_0.data : (v1_0.valid ? v1_0.data : (v2_0.valid ? v2_0.data : (v3_0.valid ? v3_0.data : (v4_0.valid ? v4_0.data : (v5_0.valid ? v5_0.data : (v6_0.valid ? v6_0.data : (v7_0.data)))))));

    OutView v0_1 = out_row0<1>();
    OutView v1_1 = out_row1<1>();
    OutView v2_1 = out_row2<1>();
    OutView v3_1 = out_row3<1>();
    OutView v4_1 = out_row4<1>();
    OutView v5_1 = out_row5<1>();
    OutView v6_1 = out_row6<1>();
    OutView v7_1 = out_row7<1>();
    out_v[1] = v0_1.valid || v1_1.valid || v2_1.valid || v3_1.valid || v4_1.valid || v5_1.valid || v6_1.valid || v7_1.valid;
    out_d[1] = v0_1.valid ? v0_1.data : (v1_1.valid ? v1_1.data : (v2_1.valid ? v2_1.data : (v3_1.valid ? v3_1.data : (v4_1.valid ? v4_1.data : (v5_1.valid ? v5_1.data : (v6_1.valid ? v6_1.data : (v7_1.data)))))));

    OutView v0_2 = out_row0<2>();
    OutView v1_2 = out_row1<2>();
    OutView v2_2 = out_row2<2>();
    OutView v3_2 = out_row3<2>();
    OutView v4_2 = out_row4<2>();
    OutView v5_2 = out_row5<2>();
    OutView v6_2 = out_row6<2>();
    OutView v7_2 = out_row7<2>();
    out_v[2] = v0_2.valid || v1_2.valid || v2_2.valid || v3_2.valid || v4_2.valid || v5_2.valid || v6_2.valid || v7_2.valid;
    out_d[2] = v0_2.valid ? v0_2.data : (v1_2.valid ? v1_2.data : (v2_2.valid ? v2_2.data : (v3_2.valid ? v3_2.data : (v4_2.valid ? v4_2.data : (v5_2.valid ? v5_2.data : (v6_2.valid ? v6_2.data : (v7_2.data)))))));

    OutView v0_3 = out_row0<3>();
    OutView v1_3 = out_row1<3>();
    OutView v2_3 = out_row2<3>();
    OutView v3_3 = out_row3<3>();
    OutView v4_3 = out_row4<3>();
    OutView v5_3 = out_row5<3>();
    OutView v6_3 = out_row6<3>();
    OutView v7_3 = out_row7<3>();
    out_v[3] = v0_3.valid || v1_3.valid || v2_3.valid || v3_3.valid || v4_3.valid || v5_3.valid || v6_3.valid || v7_3.valid;
    out_d[3] = v0_3.valid ? v0_3.data : (v1_3.valid ? v1_3.data : (v2_3.valid ? v2_3.data : (v3_3.valid ? v3_3.data : (v4_3.valid ? v4_3.data : (v5_3.valid ? v5_3.data : (v6_3.valid ? v6_3.data : (v7_3.data)))))));

    OutView v0_4 = out_row0<4>();
    OutView v1_4 = out_row1<4>();
    OutView v2_4 = out_row2<4>();
    OutView v3_4 = out_row3<4>();
    OutView v4_4 = out_row4<4>();
    OutView v5_4 = out_row5<4>();
    OutView v6_4 = out_row6<4>();
    OutView v7_4 = out_row7<4>();
    out_v[4] = v0_4.valid || v1_4.valid || v2_4.valid || v3_4.valid || v4_4.valid || v5_4.valid || v6_4.valid || v7_4.valid;
    out_d[4] = v0_4.valid ? v0_4.data : (v1_4.valid ? v1_4.data : (v2_4.valid ? v2_4.data : (v3_4.valid ? v3_4.data : (v4_4.valid ? v4_4.data : (v5_4.valid ? v5_4.data : (v6_4.valid ? v6_4.data : (v7_4.data)))))));

    OutView v0_5 = out_row0<5>();
    OutView v1_5 = out_row1<5>();
    OutView v2_5 = out_row2<5>();
    OutView v3_5 = out_row3<5>();
    OutView v4_5 = out_row4<5>();
    OutView v5_5 = out_row5<5>();
    OutView v6_5 = out_row6<5>();
    OutView v7_5 = out_row7<5>();
    out_v[5] = v0_5.valid || v1_5.valid || v2_5.valid || v3_5.valid || v4_5.valid || v5_5.valid || v6_5.valid || v7_5.valid;
    out_d[5] = v0_5.valid ? v0_5.data : (v1_5.valid ? v1_5.data : (v2_5.valid ? v2_5.data : (v3_5.valid ? v3_5.data : (v4_5.valid ? v4_5.data : (v5_5.valid ? v5_5.data : (v6_5.valid ? v6_5.data : (v7_5.data)))))));

    OutView v0_6 = out_row0<6>();
    OutView v1_6 = out_row1<6>();
    OutView v2_6 = out_row2<6>();
    OutView v3_6 = out_row3<6>();
    OutView v4_6 = out_row4<6>();
    OutView v5_6 = out_row5<6>();
    OutView v6_6 = out_row6<6>();
    OutView v7_6 = out_row7<6>();
    out_v[6] = v0_6.valid || v1_6.valid || v2_6.valid || v3_6.valid || v4_6.valid || v5_6.valid || v6_6.valid || v7_6.valid;
    out_d[6] = v0_6.valid ? v0_6.data : (v1_6.valid ? v1_6.data : (v2_6.valid ? v2_6.data : (v3_6.valid ? v3_6.data : (v4_6.valid ? v4_6.data : (v5_6.valid ? v5_6.data : (v6_6.valid ? v6_6.data : (v7_6.data)))))));

    OutView v0_7 = out_row0<7>();
    OutView v1_7 = out_row1<7>();
    OutView v2_7 = out_row2<7>();
    OutView v3_7 = out_row3<7>();
    OutView v4_7 = out_row4<7>();
    OutView v5_7 = out_row5<7>();
    OutView v6_7 = out_row6<7>();
    OutView v7_7 = out_row7<7>();
    out_v[7] = v0_7.valid || v1_7.valid || v2_7.valid || v3_7.valid || v4_7.valid || v5_7.valid || v6_7.valid || v7_7.valid;
    out_d[7] = v0_7.valid ? v0_7.data : (v1_7.valid ? v1_7.data : (v2_7.valid ? v2_7.data : (v3_7.valid ? v3_7.data : (v4_7.valid ? v4_7.data : (v5_7.valid ? v5_7.data : (v6_7.valid ? v6_7.data : (v7_7.data)))))));
    out_result(out_v, out_d);
}

// Debug view: batch-forward every PE's local accumulator.  One wildcard
// dimension per USE_CHILD_QUERY, so the 8 rows are brought out separately
// and the query assembles the full 8x8 grid.
USE_CHILD_QUERY(mesh[0][*], acc_value, acc_row0, Int<16>);
USE_CHILD_QUERY(mesh[1][*], acc_value, acc_row1, Int<16>);
USE_CHILD_QUERY(mesh[2][*], acc_value, acc_row2, Int<16>);
USE_CHILD_QUERY(mesh[3][*], acc_value, acc_row3, Int<16>);
USE_CHILD_QUERY(mesh[4][*], acc_value, acc_row4, Int<16>);
USE_CHILD_QUERY(mesh[5][*], acc_value, acc_row5, Int<16>);
USE_CHILD_QUERY(mesh[6][*], acc_value, acc_row6, Int<16>);
USE_CHILD_QUERY(mesh[7][*], acc_value, acc_row7, Int<16>);
USE_CHILD_QUERY(mesh[0][*], out_view, out_row0, OutView);
USE_CHILD_QUERY(mesh[1][*], out_view, out_row1, OutView);
USE_CHILD_QUERY(mesh[2][*], out_view, out_row2, OutView);
USE_CHILD_QUERY(mesh[3][*], out_view, out_row3, OutView);
USE_CHILD_QUERY(mesh[4][*], out_view, out_row4, OutView);
USE_CHILD_QUERY(mesh[5][*], out_view, out_row5, OutView);
USE_CHILD_QUERY(mesh[6][*], out_view, out_row6, OutView);
USE_CHILD_QUERY(mesh[7][*], out_view, out_row7, OutView);

QUERY(acc_grid, AccGrid8) {
    AccGrid8 snapshot;
    snapshot[0][0] = acc_row0<0>();
    snapshot[0][1] = acc_row0<1>();
    snapshot[0][2] = acc_row0<2>();
    snapshot[0][3] = acc_row0<3>();
    snapshot[0][4] = acc_row0<4>();
    snapshot[0][5] = acc_row0<5>();
    snapshot[0][6] = acc_row0<6>();
    snapshot[0][7] = acc_row0<7>();
    snapshot[1][0] = acc_row1<0>();
    snapshot[1][1] = acc_row1<1>();
    snapshot[1][2] = acc_row1<2>();
    snapshot[1][3] = acc_row1<3>();
    snapshot[1][4] = acc_row1<4>();
    snapshot[1][5] = acc_row1<5>();
    snapshot[1][6] = acc_row1<6>();
    snapshot[1][7] = acc_row1<7>();
    snapshot[2][0] = acc_row2<0>();
    snapshot[2][1] = acc_row2<1>();
    snapshot[2][2] = acc_row2<2>();
    snapshot[2][3] = acc_row2<3>();
    snapshot[2][4] = acc_row2<4>();
    snapshot[2][5] = acc_row2<5>();
    snapshot[2][6] = acc_row2<6>();
    snapshot[2][7] = acc_row2<7>();
    snapshot[3][0] = acc_row3<0>();
    snapshot[3][1] = acc_row3<1>();
    snapshot[3][2] = acc_row3<2>();
    snapshot[3][3] = acc_row3<3>();
    snapshot[3][4] = acc_row3<4>();
    snapshot[3][5] = acc_row3<5>();
    snapshot[3][6] = acc_row3<6>();
    snapshot[3][7] = acc_row3<7>();
    snapshot[4][0] = acc_row4<0>();
    snapshot[4][1] = acc_row4<1>();
    snapshot[4][2] = acc_row4<2>();
    snapshot[4][3] = acc_row4<3>();
    snapshot[4][4] = acc_row4<4>();
    snapshot[4][5] = acc_row4<5>();
    snapshot[4][6] = acc_row4<6>();
    snapshot[4][7] = acc_row4<7>();
    snapshot[5][0] = acc_row5<0>();
    snapshot[5][1] = acc_row5<1>();
    snapshot[5][2] = acc_row5<2>();
    snapshot[5][3] = acc_row5<3>();
    snapshot[5][4] = acc_row5<4>();
    snapshot[5][5] = acc_row5<5>();
    snapshot[5][6] = acc_row5<6>();
    snapshot[5][7] = acc_row5<7>();
    snapshot[6][0] = acc_row6<0>();
    snapshot[6][1] = acc_row6<1>();
    snapshot[6][2] = acc_row6<2>();
    snapshot[6][3] = acc_row6<3>();
    snapshot[6][4] = acc_row6<4>();
    snapshot[6][5] = acc_row6<5>();
    snapshot[6][6] = acc_row6<6>();
    snapshot[6][7] = acc_row6<7>();
    snapshot[7][0] = acc_row7<0>();
    snapshot[7][1] = acc_row7<1>();
    snapshot[7][2] = acc_row7<2>();
    snapshot[7][3] = acc_row7<3>();
    snapshot[7][4] = acc_row7<4>();
    snapshot[7][5] = acc_row7<5>();
    snapshot[7][6] = acc_row7<6>();
    snapshot[7][7] = acc_row7<7>();
    return snapshot;
}
