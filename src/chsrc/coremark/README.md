# Chisel CoreMark：GSIM 与 Verilator

两条路径使用同一个 `rv64.Core` 和同一个 10 轮静态链接 RV64IM 裸机镜像。
测试协议参见 [`svsrc/coremark/README.md`](../../svsrc/coremark/README.md)。
本目录新增的是 Chisel → CHIRRTL → GSIM → C++ 路径，不经过 firtool 或 SystemVerilog。

## 运行

在仓库根目录执行：

```bash
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
  bash chsrc/coremark/run-gsim.sh
```

依赖本工程的 sbt/Chisel、`gsim`、`clang++-19`（或更高版本）和 make。
GSIM 的生成代码使用 `_BitInt`，并显式检查 Clang 版本。
可通过 `GSIM=/path/to/gsim`、`GSIM_CXX=/path/to/clang++` 指定工具，
通过 `GSIM_CXXFLAGS` 覆盖默认 `-O3 -std=c++17` 编译选项。
参考 [GSIM 上游说明](https://github.com/OpenXiangShan/gsim)。

脚本先生成 `chsrc/generated/gsim/CoreMarkGSIM.fir`，再构建
`chsrc/coremark/gsim_build/coremark`。生成日志在 `gsim_build/generate.log`。
镜像路径相对于调用目录解析；必须显式设置 `COREMARK_BIN`。
模型生成后，可增量构建或直接重复运行：

```bash
make -C chsrc/coremark -f Makefile.gsim build
COREMARK_BIN="$PWD/coremark/coremark/rv64im-baremetal/build/coremark.bin" \
  taskset -c 0 chsrc/coremark/gsim_build/coremark
```

原有 Verilator 路径：

```bash
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
  bash chsrc/coremark/run.sh
```

## 驱动与计时

`gsim_main.cpp` 沿用 `main.cpp` 的镜像加载、128 KiB 独立指令/数据存储器、
尾部 NOP/清零、字节写掩码、地址检查、异常检查和十亿周期超时。
只有向 `0x10000000` 写入 `0x434f52454d41524b`、掩码为 `0xff` 才算完成。
本地周期数必须等于 Core 的 `cycle_count`。

GSIM 的 `step()` 提交前一轮算出的寄存器下一状态，然后计算当前周期组合逻辑，
不能当作 Verilator 的组合 `eval()` 多次调用。
`GenerateCoreCHIRRTL.scala` 的 wrapper 将两个纯组合 BlackBox 连接到 C++
指令/数据读取回调，数据口始终 ready。数据读取携带 `cycle_count` 作为 epoch，
确保连续相同地址访问也重新读取宿主存储器。
写操作仍在 C++ 主循环中、接受的 `step()` 前提交一次；回调不提交写操作。
因此没有额外存储器等待拍，也没有修改 Core 流水线。

wrapper 仅导出本驱动使用的标量监测端口。GSIM `ed45bc9` 对顶层 Vec 输出
生成的 getter 返回类型不正确，所以未导出整数/浮点寄存器数组；Core 内部仍保留这些寄存器。
使用 GSIM 默认层级分隔符，避免聚合展开名称与现有下划线名称冲突。

`COREMARK_SIM_RESULT` 的计时只覆盖复位后的仿真循环，包含宿主内存服务与
完成写接受周期，不包含 Scala elaboration、模型生成、C++ 编译、镜像加载或复位。
`cycles_per_wall_second` 是宿主仿真吞吐量，不是 CoreMark 分数或硬件频率。
本 workload 为 RV64IM，结果不代表 RV64FD 指令的功能或性能覆盖。

## 2026-09-28 实测

- 宿主：Intel Core i9-14900K，Linux x86-64；单进程固定 CPU 0。
- Chisel 7.15.0、Scala 2.13.18、sbt 1.11.0。
- GSIM `ed45bc9`（build 2026-09-22），Clang 19.1.7，`-O3 -std=c++17`。
- 对照：Verilator 5.040，G++ 11.4.0，原驱动及 `-O3 -std=c++17`。
- 两个后端各预热一次，再交替测量各五次；构建不在测量阶段进行。
- 镜像：`ITERATIONS=10`、`TOTAL_DATA_SIZE=2000`，8588 字节。
- 镜像 SHA-256：`e40641b606020901d34b949f1d54be0cd55ddf0bfd96ba9635b3775de1580ceb`。

