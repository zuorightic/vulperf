# SystemC RV64IMFD 五级流水线核（svsrc/core 的镜像实现）

`scsrc/core/` 是 `svsrc/core/` 手写 SystemVerilog 的**可综合 SystemC 镜像**。目标不是
行为近似，而是逐周期一致：相同的模块划分、相同的流水寄存器、相同的多周期单元占用
拍数和相同的 response 延迟。

## 模块与文件对应

| SystemVerilog | SystemC | 说明 |
| --- | --- | --- |
| `Core.sv` | `Core.h` | IF/ID/EX/MEM/WB 五级流水、旁路、load-use 气泡、访存握手、CSR 旁路 |
| `BranchPredictor.sv` | `BranchPredictor.h` | 64 项直接映射 BTB + 2-bit 饱和计数器，异步低有效复位 |
| `MDU.sv` | `MDU.h` | RV64M：乘法 2 拍、除法/取余 32 组（响应 age 2 / 31） |
| `FPU.sv` | `FPU.h` | RV64FD 单发射单元：IDLE/COMPUTE/ITERATE/PACK/RESPONSE 五态 |
| `FPDivSqrt.sv` | `FPDivSqrt.h` | 浮点除法/开方有效数迭代单元（FDU），每次 64 迭代 |

顶层接口与 `Core.sv` 一致：组合式取指（`ifetch_valid/ifetch_addr/ifetch_inst`），
数据侧同拍 `valid/ready` 事务，8 字节对齐地址、小端字节 lane 与 `dmem_wmask`，
以及寄存器堆、CSR、流水占用、错误上下文和预测器计数的调试输出。

## 结构约定

每个模块用同一套结构对应 SV 的两个过程块：

* `comb()` ← `always_comb`：纯组合运算，写输出端口并计算 `next_*` 值；
* `seq()` ← `always_ff`：在 `clk.posedge()` 上提交寄存器，读旧值、写新值，
  完全对应非阻塞赋值语义；
* `eval()`：单个 `SC_METHOD`，敏感于时钟和全部组合输入，先执行 `seq()` 再执行
  `comb()`，因此一个信号只有一个驱动进程（SystemC 规则 E115），同时保持
  “边沿后输出立刻反映新寄存器状态”的 RTL 时序。

位宽语义刻意与 RTL 对齐：`sc_uint<N>` 用于 N ≤ 64 的向量（SystemC 的 `sc_uint`
上限即 64 位），更宽的向量（65/66/106/128/130/256 位）使用 `sc_biguint<N>`，
并且总是在指定宽度的变量里完成赋值，使截断/回绕行为与 SystemVerilog 的赋值上下文
一致。所有内部运算都取自 `svsrc/core`，没有引入浮点、动态分配或不定长循环。

## 多周期行为（没有“假装等待”）

关键状态机的等待都由真实寄存器逐拍推进，测试对拍数做精确断言：

* MDU：`s1_ready` 在 busy 期间为低；乘法结果在响应 age 2 出现，除法/取余在 age 31
  出现，`remaining` 逐拍递减；输出被反压时保持稳定且继续拒绝输入。
* FPDivSqrt：接受请求后 `iteration_q` 从 0 数到 64，每拍完成一次 radix-2 迭代，
  `resp_valid` 恰好在 age 65 拉高；除法使用 65 位除数/余数寄存器，开方每拍处理两位
  被开方数。
* FPU：`IDLE→COMPUTE→(ITERATE)→PACK→RESPONSE`，普通/直通结果响应 age 3，
  有限除法/开方响应 age 68（`COMPUTE` 启动子单元、64 次迭代、共享 packer 寄存器），
  与 `svsrc/core/FPU.sv` 完全一致。
* Core：EX 级分支解析、错误上下文、MDU/FPU 占用期间 ID 级停顿、MEM 反压时 WB
  仍可退休并保存旁路操作数，全部按 SV 的块内顺序建模。

## 构建与验证

```bash
make -C scsrc/test test        # MDU / FDU / FPU 模块单元测试
make -C scsrc/test fpu-vectors # 追加 1366 条 VUL FPU 向量回放
make -C scsrc/isatest test     # ISA 功能验证：132 个 JSON 用例 + 定向流水线用例
make -C scsrc/isatest compare  # 与 Verilator 版 SV 核逐字段对拍
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
    bash scsrc/coremark/run.sh      # 10 轮 CoreMark 仿真效率实测
```

验证结构与 `svsrc` 一侧对齐：`scsrc/isatest` 负责 ISA 功能验证（SystemC 驱动
`main.cpp` + `run.py` + `test_pipeline.py`），`scsrc/test` 负责多周期单元的单元测试。
结论：132 个 RV64IMFD ISA 用例加 8 个定向流水线用例，在内存等待 0/1/3/7 拍下与
`svsrc/core` 的 Verilator 模型逐字段（周期数、退休数、整数/浮点寄存器、`fflags`/`frm`、
watch 内存、错误上下文、预测器计数）完全一致。细节见 `scsrc/isatest/README.md` 与
`scsrc/test/README.md`。

CoreMark 实测（427 万周期）同样与 Verilator 版 SV 核架构结果完全一致
（`cpi=1.159444`、`magic=0x434f52454d41524b`），宿主仿真速度约为 Verilator 的
1/4.6；细节与可调项见 `scsrc/coremark/README.md`。

`Core` 的构造函数第三个参数 `export_regfile`（默认 `true`）控制 32+32 个寄存器堆
调试端口是否每拍导出。它只影响观测输出，不参与流水线行为；长基准（如 CoreMark）
关闭它可以少掉约 32% 的端口写开销。`CoreMarkTop` 默认关闭，`scsrc/isatest` 与
各单元测试使用默认的完整导出。
