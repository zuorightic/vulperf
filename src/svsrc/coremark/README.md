# Verilator CoreMark 测试

使用 `svsrc/core/Core.sv` 及其分支预测、MDU、FPU 模块，直接加载与
`vulsrc/CoreMarkMain.cpp` 相同的 10 轮裸机平坦二进制。需要 Verilator、
make 和 C++17 编译器。

从项目根目录运行：

```bash
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin bash svsrc/coremark/run.sh
```

脚本支持相对于调用目录的镜像路径，自动增量构建后运行。也可手动运行：

```bash
make -C svsrc/coremark build
COREMARK_BIN=/absolute/path/to/coremark.bin svsrc/coremark/obj_dir/coremark
```

`make` 可用 `VERILATOR=...` 指定工具，`JOBS=...` 指定构建并行度。
镜像必须通过 `COREMARK_BIN` 显式指定，大小为 1..131072 字节，从地址 0 加载。
指令和数据分别保存；数据尾部清零，完整的未加载指令字填充 NOP，与 Vul 测试一致。
数据口始终 ready，按小端提供 64 位读取结果，写操作按字节掩码在接受沿提交一次。

向 `0x10000000` 写入 `0x434f52454d41524b` 且写掩码为 `0xff` 表示完成。
错误完成值、越界或非对齐访问、处理器异常以及 10 亿周期内未完成均返回非零状态。
缺失或无法读取的镜像返回状态 2（运行脚本也会提前检查环境变量和路径）。

成功时输出一行 `COREMARK_SIM_RESULT`，含周期数、墙钟秒数、每秒仿真周期数、
退休指令数、CPI、分支预测/失误/BTB 命中数、预测准确率及完成值。
计时只覆盖复位后到完成写接受的仿真循环，不含构建、镜像加载或复位；
本地周期计数会与处理器的 `cycle_count` 核对。
`cycles_per_wall_second` 是宿主机上的仿真速度，并非 CoreMark 分数或硬件工作频率。

一次 Verilator 5.040 实测结果（墙钟速度随机器负载变化）：

```text
COREMARK_SIM_RESULT cycles=4268106 wall_seconds=1.799699918 cycles_per_wall_second=2371565.369 instret=3681166 cpi=1.159444 branch_predictions=697943 branch_mispredictions=100218 btb_hits=659610 branch_accuracy=0.856409 magic=0x434f52454d41524b
```
