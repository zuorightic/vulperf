// Wrapper for the handwritten SystemVerilog Core.
module Top (
    input  wire        clk,
    input  wire        rstn,
    output wire        ifetch_valid,
    output wire [63:0] ifetch_addr,
    input  wire [31:0] ifetch_inst,
    output wire        dmem_valid,
    input  wire        dmem_ready,
    output wire [63:0] dmem_addr,
    output wire        dmem_write,
    output wire [63:0] dmem_wdata,
    output wire [7:0]  dmem_wmask,
    input  wire [63:0] dmem_rdata
);

    Core u_core (
        .clk          (clk),
        .rstn         (rstn),
        .ifetch_valid (ifetch_valid),
        .ifetch_addr  (ifetch_addr),
        .ifetch_inst  (ifetch_inst),
        .dmem_valid   (dmem_valid),
        .dmem_ready   (dmem_ready),
        .dmem_addr    (dmem_addr),
        .dmem_write   (dmem_write),
        .dmem_wdata   (dmem_wdata),
        .dmem_wmask   (dmem_wmask),
        .dmem_rdata   (dmem_rdata)
    );

endmodule
