# SystemC CoreMark 仿真效率测试

使用 `scsrc/core` 的 SystemC 核，加载与 `vulsrc/CoreMarkMain.cpp`、
`svsrc/coremark` 完全相同的 10 轮裸机平坦二进制，测量从复位释放到 MMIO 完成写被接受
这段仿真循环的效率，并与 Verilator 版手写 SV 核在同一镜像、同一架构结果下比较。
需要 SystemC 3.0（默认 `SYSTEMC_HOME=/opt/systemc-3.0.2`）、C++17 编译器、
make 和 Python 3.9+；`compare.py` 还需要 Verilator。

## 快速开始

```bash
# 运行（自动增量构建）
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin bash scsrc/coremark/run.sh

# 与 Verilator 版比较（--fair 用相同优化级别重建 Verilator 模型）
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
    python3 scsrc/coremark/compare.py --fair --repeats 3

# 两遍 PGO 构建（覆盖 obj_dir/coremark），再做上面的比较
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin make -C scsrc/coremark pgo
```

`run.sh` 支持相对调用目录的镜像路径并自动增量构建；`make -C` 形式的命令运行在
`scsrc/coremark` 目录内，相对路径请以该目录或绝对路径给出。

## 编译与运行参数

`scsrc/coremark/Makefile` 默认使用本机实测最快的一组参数，可用变量逐个关闭：

| 参数 | 默认 | 作用 | 实测影响 |
| --- | --- | --- | --- |
| `CXX` | `clang++`（无则 `g++`） | 编译器 | clang++ 比 g++ 快约 12% |
| `OPT` | `-O3 -DNDEBUG` | Release 优化，零调试信息 | `-DNDEBUG` 单独约 +2% |
| `NATIVE` | `1` | `-march=native -mtune=native` | 与 `-flto -fno-plt` 合计约 +6% |
| `LTO` | `1` | `-flto` | 同上 |
| `make pgo` | 关闭 | 两遍 PGO（训练一次再带 profile 重编） | 约 +20% |

均未使用 `-g`：SystemC 驱动与 Verilator 模型都是零调试信息、`VM_TRACE=0` 无波形。
预装的 `libsystemc.so.3.0.2` 也已经是 Release（`-O3 -DNDEBUG`，无 debug 段），
所以不需要重建 SystemC 库。

运行期还有一个可选项：环境变量 `SC_SIGNAL_WRITE_CHECK=DISABLE` 关闭 SystemC 的
多驱动写检查。在这份模型上实测**没有收益**（约 -1%，属噪声范围），因为它只影响信号
写入路径的一小部分，因此默认不开。

`compare.py` 默认比较“各自出厂参数”：SystemC 用上面的优化参数，Verilator 用
`svsrc/coremark` 的默认构建——注意本机 `verilated.mk` 把热路径文件编成 `clang++ -Os`
（且该 `-Os` 在编译行最后，会覆盖 `-CFLAGS` 里的 `-O3`），所以默认比较其实对 SystemC
有利。`--fair` 会以相同参数（`-O3 -march=native -DNDEBUG`）临时重建 Verilator 模型，
给出同优化级别的结果。

## 实测（同一台机器、同一镜像；`compare.py` 会现算，单位 cycles/s）

| SystemC 构建 | Verilator 构建 | SystemC | Verilator | 差距 |
| --- | --- | --- | --- | --- |
| 优化参数 | 出厂（热路径 `-Os`） | 650 210 | 2 386 059 | 3.67x |
| 优化参数 | `--fair`（`-O3 -march=native`） | 647 486 | 2 560 596 | 3.95x |
| 优化参数 + PGO | 出厂（`-Os`） | 764 695 | 2 379 016 | 3.11x |
| 优化参数 + PGO | `--fair`（`-O3 -march=native`） | 787 211 | 2 559 613 | 3.25x |

调优前后对比：最初的 `g++ -O3` + 时钟线程版本约 53.6 万 cycles/s，拉满参数并加 PGO 后
约 78.7 万 cycles/s（+47%），与同优化级别的 Verilator 差距从 4.6x 收到 3.25x。
所有配置的架构结果都完全一致：`cycles=4268106 instret=3681166 cpi=1.159444`
`branch_predictions=697943 branch_mispredictions=100218 btb_hits=659610`
`branch_accuracy=0.856409 magic=0x434f52454d41524b`。

剩余差距来自执行模型而非编译选项：Verilator 把 RTL 编译成静态调度的 C++ 循环，
SystemC 每个时钟沿都要经过内核调度器、端口/信号更新与 delta 周期（本模型每个时钟沿
约 5~10 个 delta），因此在不改动建模风格的前提下，编译/运行参数能拿到的收益已经基本
取尽（约 +47%）。

## 镜像与完成机制（与 SV 侧一致）

* 镜像路径只能通过环境变量 `COREMARK_BIN` 传入，大小为 1..131072 字节，从地址 0 加载；
  指令与数据为两份独立镜像：数据尾部清零，未加载的指令字填充 NOP（`addi x0,x0,0`）。
* 数据口始终 ready，按小端提供 64 位读取，写操作按字节掩码提交一次。
* 向 `0x10000000` 写入 `0x434f52454d41524b`（`COREMARK`）且写掩码为 `0xff` 表示完成。
* 完成值错误、越界或非对齐访问、处理器异常、10 亿周期内未完成，或本地周期计数与
  核的 `cycle_count` 不符，都以非零状态退出；镜像缺失/不可读返回状态 2。

完成判定在时钟低相位检查核当拍发出的写事务，并在紧随其后的接受沿停止计时，与
Verilator 驱动“在 `clk=0` 求值、在下一个上升沿完成事务”的相位一致。核的 `dmem_*`
是组合输出，数据存储器因此在低相位采样/提交；若在上升沿采样会与它们竞争。
时钟使用 `sc_clock`（而不是时钟线程），这也是上面参数之一。

## 输出

成功时输出一行 `COREMARK_SIM_RESULT`，字段与 SV 驱动完全相同：周期数、墙钟秒数、
每秒仿真周期数、退休指令数、CPI、分支预测/失误/BTB 命中数、预测准确率与完成值。
计时只覆盖复位后到完成写接受的仿真循环，不含构建、镜像加载与复位。
`cycles_per_wall_second` 是宿主机上的仿真速度，不是 CoreMark 分数或硬件工作频率。

## 可调项

* `COREMARK_EXPORT_REGFILE=1`：每拍也导出 32 个整数与 32 个浮点寄存器调试端口
  （默认关闭以贴近 Verilator 版的有效工作量）。同一镜像下开启后从约 51.9 万降到
  约 36 万 cycles/s，即完整状态观测约增加 32% 开销；该开关只影响调试输出，
  不影响架构行为。
* `COREMARK_TRACE=N`：向 stderr 打印前 N 个周期的取指流与整数寄存器，用于定位差异
  （会自动打开寄存器导出）。

## 与 ISA 验证的关系

CoreMark 首次运行就暴露了一个 ISA 级缺陷：负偏移 `jal` 的 21 位立即数符号扩展少填了
第 20 位（`ins[31]`），导致循环回跳目标变成 `0xfffffffffff00018`。该缺陷在只含前向跳转的
ISA 用例中不会出现，现已修复，并在 `scsrc/isatest/test_pipeline.py` 增加了“负偏移 JAL +
循环退出”的定向回归用例（同时与 SV 核对）。功能正确性验证见 `scsrc/isatest`，
多周期单元的时序验证见 `scsrc/test`。
