# RV64IMFD 五级流水线 VulCPP 核心

`Core.hpp` 是顶层硬件模块，项目根目录为本目录。它实现单发射、顺序、五级 RV64IMFD 核心。整数与浮点寄存器堆各含 32 个 64 位寄存器；单精度值在浮点寄存器中采用 NaN-boxing。

## 功能事务接口

```text
ifetch(addr) -> inst
dmem(addr, write, wdata, wmask) -> ready, rdata
```

- `ifetch` 无等待，每周期最多完成一次 32 位指令读取。
- `dmem` 是原子 valid-ready 事务；`ready=false` 时核心以相同参数重试。
- 数据总线地址按 8 字节对齐，`wdata` 和 `wmask` 已按原有效地址的低三位移到对应 byte lane。
- load 返回一个从对齐地址开始的 64 位小端字，核心负责 lane 截取和扩展。

取指元数据显式携带 `predicted_next_pc`，EX 级以实际 next PC 与预测值比较来统一产生重定向。

当前默认实现已升级为 64 项直接映射 BTB 和每项 2-bit 饱和计数器。条件分支的新表项初始化为弱不跳转，无条件 `JAL/JALR` 命中后直接使用已学习目标。`CoreDynamic.hpp` 和 `CoreStatic.hpp` 提供相同接口及模块层级的动态/静态 A/B 顶层；`branch_stats` query 返回预测数、误预测数和 BTB 命中数。

BTB 使用 `PC[7:2]` 作为 64 项索引、`PC[63:8]` 作为 tag。同周期 IF 查询读取更新前状态，EX 中解析完成的控制流在周期末训练表项；数据端停顿时不会重复训练。条件分支计数器的 `00/01` 预测不跳转、`10/11` 预测跳转，taken 饱和加一、not-taken 饱和减一。

## 仿真观测

- `status` query 返回周期数、退休数、流水级占用、整数/浮点乘除忙状态、`fflags`、`frm` 和待报告错误上下文。
- `registers` query 返回 32 个整数寄存器的快照，`x0` 始终为零。
- `float_registers` query 返回 32 个浮点寄存器的原始 64 位快照；与整数寄存器不同，`f0` 是普通可写寄存器。

非法指令及非对齐指令/数据地址随指令到达 WB 后通过 `status.error_pending` 和错误上下文报告；JSON 运行器会将其视为测试失败。

RV64M 运算由独立的阻塞式 `MDU.hpp` 完成，内部是时序优化的阻塞式状态机（IDLE/PREP/MUL_TERM/MUL_SHIFT/MUL_ACC/MUL_FINISH/DIV_RUN/DIV_FINISH/RESULT/RESPONSE）。`s1input` 仅锁存操作数与控制信号，PREP 完成符号处理；乘法数据通路每 3 拍生成一个 16×16 部分积并累加进 106 位累加器，共 16 项，`MUL_FINISH` 完成高低半选择与符号恢复；除法数据通路不使用宿主 `/` 或 `%`，每拍执行一步不恢复除法，`groups==63`（比较先于自增）时进入收尾。除零、最小负数除以 `-1` 和 W 结果符号扩展均遵循 RV64M。`status` query 的 `remaining` 字段按状态精确给出到响应的剩余周期数并饱和于 63。

MDU 只允许一条在途指令。EX 在 `s1input` 成功后逐周期轮询 `sNoutput`；输出握手周期仍保持输入端 not-ready，周期边界释放 busy 后，下一周期才能接收新输入。乘法/除法对外延迟分别为 52 拍与 68 拍（`CORE_MUL_LATENCY=52`、`CORE_DIV_LATENCY=68` 仅作文档说明）。核心参数包括默认值为 0 的 `RESET_PC`，以及默认值为 1 的 `ENABLE_BRANCH_PREDICTOR`。

## RV64FD 浮点单元与核心集成

`FPU.hpp` 是接入核心 EX 级的阻塞式 RV64FD 计算单元。输入接口 `s1input(inst, rs1, rs2, rs3, frm)` 直接使用 RISC-V 指令编码作为控制码，输出接口 `sNoutput(result, fflags)` 返回浮点寄存器位型或整数结果及本条指令产生的 `NV/DZ/OF/UF/NX`。为压平长组合锥，非迭代路径展开为显式多拍状态机：算术/融合运算交给 `FPUArithmetic` 子模块（分段 256 位加法器、每拍一个 16×16 部分积的乘法阵列、FMA 对齐/求和流水），转换走 CVT_* 状态，规格化/舍入/打包走多拍 PACK_* 状态；DivSqrt 仍由固定 64 次迭代的 `FPDivSqrt` 承担。输出成功当周期不接收新输入，下一周期恢复 ready。EX 在请求成功后逐周期轮询输出，并阻塞后续指令直到结果被接收。

FPU 现在拥有两个子实例：`FPUArithmetic`（`FPUArithmetic.hpp`，通过结构体 `ARG(FpuArithRequest)` 传输已解包操作数，返回 `FpuArithResult` 未舍入中间值或旁路结果）与 `FPDivSqrt`，均通过 `CHILD_INSTANCE`/`USE_CHILD_SERVICE` 引用。`FPUArithmetic.hpp` 与 `svsrcnew/FPUArithmetic.sv` 保持同一套流水线微架构：寄存器组一一对应（47 个），特殊值（NaN/Inf/零）判定与参考实现一样是操作数寄存器的组合逻辑，在进入对应状态当拍同时驱动响应就绪条件、响应数据与状态机，而非在请求接受时寄存；对齐量、公共指数也按参考实现分状态寄存，每个 ADD_*/FMA_SUM* 状态只承担一级浅加法段。整数、位操作及特殊结果以 direct 形式旁路浮点打包，但仍经过相同的 PACK 寄存器级。新结构已通过 VUL 仿真回归（1366 例含与宿主 `libm` 的随机差分）及 `vultools/vulrtlgen -t vulsrc/core/FPU.hpp -p vulsrc/core` 生成测试，生成 RTL 的 Verilator lint（`-Wno-fatal`）退出码为 0。

以请求调用后 `sim_nextcycle()` 的推进次数计：misc 类 20，加减 21（特殊值）/31（普通），乘法 21（特殊值）/86（普通），融合乘加 21/98，f2i 与 op8/op26 转换 21，i2f(op24) 26，DivSqrt 特殊值 22、迭代 87。响应未被接收时一直保持 busy；输出握手当周期也不能接收新输入。

该单元覆盖 F/D 加减乘除、平方根、四种融合乘加、符号注入、min/max、比较、分类、S/D 相互转换、S/D 与 W/WU/L/LU 的转换及 `FMV` 位搬运。核心译码还支持 `FLW/FLD/FSW/FSD`，并实现 `fflags`、`frm`、`fcsr` 的 CSR 读改写。FPU 异常标志随对应指令到达 WB 后才粘滞 OR 到架构 `fflags`；CSR 与相邻 FPU 指令之间具有 `frm/fflags` 转发，因此无需插入软件空操作。F/D 共用请求、响应、解包、分类、规格化和舍入打包通路；算术内部只使用定宽 `Int` 的移位、加减、比较和乘法。非 NaN-boxed 单精度输入被视为规范 qNaN；算术 NaN 结果按 RISC-V 规范生成为规范 NaN。`FPUMain.cpp` 继续提供不依赖核心的独立单元测试。

有限非零除法与平方根交给 `FPDivSqrt.hpp` 专用迭代子模块。除法每周期生成一个扩展商位，平方根每周期处理一组二进制位并生成一个根位，两者都迭代 64 次；完成后把 magnitude、scale 和 sticky 信息返回 FPU 的共享舍入器。NaN、无穷、零、除零及负数开方等特殊情况在 FPU 前端直接完成，因此除法/平方根的对外返回周期由输入类别决定，调用方必须持续轮询 `sNoutput`，不能依赖固定延迟。

浮点源操作数具有独立的 EX/MEM、MEM/WB 旁路；浮点 load-use 会停顿一拍，FPU 结果可直接供下一条浮点计算或 store 使用。`FLW` 在写浮点寄存器时补齐高 32 位全 1，`FSW` 只写低 32 位对应的四个 byte lane。
