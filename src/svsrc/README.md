# SystemVerilog RV64IMFD 对照实现

`core/` 保存参考 `vulsrc/core/` 手写的 SystemVerilog 实现。它不使用 `vulrtlgen` 的
输出；每个状态机、流水寄存器和握手由常规 `always_ff` / `always_comb` 描述，以便作为
独立的 Verilator 对照实现。

当前已落地并可独立构建的关键状态模块为：

- `BranchPredictor.sv`：64 项 BTB、2-bit BHT 和统计计数器；
- `MDU.sv`：3 周期乘法、32 周期除法/取余，以及输入/输出阻塞握手；
- `queue.sv`、`ram_generic.sv`：生成 RTL 的运行时依赖。

在 `test/` 目录运行 `make mdu` 可用 Verilator 执行 MDU 单测；它覆盖乘法、带符号
除法和取余、W 操作符号扩展，以及 response valid-ready 时序。`make lint` 对两个模块执行
Verilator lint。
