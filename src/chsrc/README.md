# Chisel 对比实现基础项目

本目录是独立的 sbt/Chisel 工程，尚未实现 RV64 核心。`rv64.Smoke` 仅验证
本机 Scala → Chisel → CIRCT/firtool → SystemVerilog → Verilator 工具链；
不代表与 VUL/SV 核心的功能、周期或仿真性能已经可比。

## 固定版本

- Chisel 及 chisel-plugin：**7.15.0**
- Scala：**2.13.18**（编译插件按完整 Scala 版本匹配）
- sbt：**1.11.0**，由 `project/build.properties` 指定

本机于 2026-09-12 实测使用 OpenJDK **17.0.20**、CIRCT firtool **1.158.0**、
Verilator **5.040**。firtool 由 Chisel 的解析机制获取；本次使用本机已有的
`~/.cache/llvm-firtool/1.158.0/bin/firtool`，不要求 PATH 中存在独立 firtool。
不要将旧 Chisel 版本的 firtool 强行注入新版本构建。

## 使用

从仓库根目录执行：

```bash
make -C chsrc compile   # 编译 Scala/Chisel 源码
make -C chsrc rtl       # 生成 generated/Smoke.sv
make -C chsrc lint      # 生成 RTL 并执行 Verilator -Wall，警告也视为失败
make -C chsrc test      # 完整生成、lint、C++ 构建和 1024 拍仿真
make -C chsrc versions # 打印 Java/sbt/Scala/依赖/Verilator 版本
```

也可以直接执行：

```bash
cd chsrc
sbt -batch compile
sbt -batch 'runMain rv64.Generate --target-dir generated'
```

需要 JDK 17、sbt、make、Verilator 及可用的 C++ 编译工具链。首次构建可能
需要联网下载 sbt、Scala、Chisel 和 firtool；后续通常复用本机缓存。
sbt 需要对 `~/.sbt` 等缓存目录的写权限，即使依赖已经缓存也要写锁文件。
在限制 home 写入的沙箱中需要授权构建，不是通过修改全局 sbt 配置解决。
系统安装的 `scala` 版本不参与此工程的编译，版本由 sbt 工程配置决定。

## 目录与验证范围

- `build.sbt`：库、编译插件及 Scala 版本。
- `src/main/scala/rv64/Smoke.scala`：具名 IO Bundle、同步复位寄存器和 RTL 生成入口。
- `test/smoke.cpp`：直接仿真生成 RTL，测试 enable、保持、输入到输出的时钟边界、
  64 位回绕加法以及运行中复位。
- `generated/`：RTL 产物，不纳入版本控制。
- `build/smoke/`：Verilator 构建产物，不纳入版本控制。
- `target/`、`project/target/`：sbt 缓存产物，不纳入版本控制。

实测 `make test` 成功，输出：

```text
Chisel generated RTL: 1024 cycles PASS (reset, hold, latency, overflow)
```

后续硬件模块可放在 `src/main/scala/rv64/`，在 `Generate` 中增加顶层选择。
现在不依赖旧版 chiseltest；环境验证直接使用 Verilator C++ 驱动，与仓库
现有 SV 测试的方式一致。IDE 可直接将此目录导入为 sbt 工程。

## Core ISA 回归驱动

`src/test/scala/rv64/ISARegressionSpec.scala` 是 `svsrc/isatest/main.cpp`
和 `run.py` 的 ChiselSim/Scala 版本。它直接读取仓库根目录的
`isatest/*.json`，不依赖额外 JSON 库，并逐周期驱动 `rv64.Core` 的组合取指
端口和 valid/ready 数据存储器端口。测试会检查：指令/数据地址范围与对齐、
读数据在接受拍有效、存储仅在握手拍提交、反压时请求不变、退休数、整数/浮点
寄存器、`fflags`、`frm` 和指定内存字节。

```bash
make -C chsrc test-isa                         # 全部 JSON 向量
make -C chsrc stress-isa                       # 每笔数据访问额外阻塞 3 拍
chsrc/isatest/run.sh --filter 'addi.json'      # 选择单个向量
chsrc/isatest/run.sh --filter 'f*.json' --memory-wait 7
```

驱动选项 `--filter`、`--memory-wait`、`--max-cycles` 分别对应 SV 回归脚本的
同名选项。每个 JSON 文件均在全新 Core 实例中执行；任何功能不匹配、超时、
未预期错误或反压协议错误都会使 ScalaTest 返回非零。当前已实测
`./isatest/run.sh --filter addi.json` 通过。完整套件是否通过取决于当前
Chisel Core 已实现的指令覆盖，而驱动本身不会把未支持指令静默跳过。

## RV64M 单元

`rv64.MDU` 是对 `svsrc/core/MDU.sv` 的独立、可综合 Chisel 实现。其 Chisel
标准端口名为 `clock/reset`，数据握手为 `s1_valid/s1_ready` 和
`sn_valid/sn_ready`；`reset` 为 Chisel 标准的同步高有效复位。操作码与 SV
完全一致：`MUL..MULHU=1..4`、`DIV/DIVU/REM/REMU=5..8`。

```bash
make -C chsrc rtl-mdu       # 生成 generated/mdu/MDU.sv
make -C chsrc test-mdu      # ChiselSim/ScalaTest 周期级单元测试
make -C chsrc lint-mdu      # 生成 MDU RTL 并执行 Verilator lint
```

乘法在接收拍寄存四个 32×32 部分积，下一拍寄存交叉项合并，第二个 busy 周期
响应；除法接收时先做两次恢复除法，之后每拍再做两次，32 组覆盖 64 个商位。
不会在接收拍使用 `/` 或 `%` 预先计算除法/余数。测试涵盖精确 ready 时序、
`remaining`、输出反压、输入阻塞、符号/W 运算、零除和最小负数除以 -1，及
每个合法操作的随机差分向量。

`lint-mdu` 只关闭 Verilator 的 `UNUSEDSIGNAL`：末级组合的两次恢复除法在
输出时才消费 `div` 的最高两位商与余数进位，因而中间寄存器本身的这些位在
生成 RTL 中被静态分析为“未使用”。其余 lint 警告仍会令目标失败。

## RV64FD FPU 与 DivSqrt

`rv64.FPU` 与 `rv64.FPDivSqrt` 参考手写 SV 版本并保持相同的阻塞请求/响应
语义。FPU 采用真正的三级寄存器边界：解包、未舍入计算、统一打包；有限
`FDIV/FSQRT` 请求独立子模块，子模块存储余数/商或根并逐拍迭代 64 次。

```bash
make -C chsrc rtl-fpu
make -C chsrc lint-fpu
make -C chsrc test-fpu
```

`FPUSpec` 覆盖普通三拍路径、68 拍有限除法/开方、特殊值、FMA、转换、比较、
符号注入、输出反压和忙时输入阻塞；`FPDivSqrtSpec` 直接检查其 64 次迭代与
响应保持。所有测试通过 ChiselSim/ScalaTest 执行。

FPU 使用 Chisel 标准的高有效 `reset`（端口名为 `clock/reset`），其余数据与
握手端口使用与 SV 相同的 `s1_*`、`sn_*` 语义。`lint-fpu` 使用
`-Wno-fatal`：CIRCT 会为动态规格化/舍入表达式生成较宽的临时信号，Verilator
对未读高位报告 `UNUSEDSIGNAL`；这些不改变生成 RTL 的 lint 退出状态或功能测试。

参考：[Chisel 官方安装文档](https://www.chisel-lang.org/docs/installation)、
[Chisel 官方工程示例](https://github.com/chipsalliance/chisel)。
