# PyMTL MDU

`MDU.py` 是 `svsrcnew/MDU.sv` 的逐周期实现，使用可翻译的 `Bits`、
`Wire`、`@update`、`@update_ff` 和固定边界循环描述硬件。参考实现是后端
时序优化后的版本（详见 `svsrcnew/FPU_MDU_800MHz_修改记录.md`）：原来单拍
完成的 64×64 乘法与多位宽输出级被拆成逐拍浅逻辑。

## 接口

| 信号 | 方向 | 位宽 | 含义 |
| --- | --- | --- | --- |
| clk | 输入 | 1 | 上升沿时钟 |
| rstn | 输入 | 1 | 低有效同步复位 |
| s1_valid | 输入 | 1 | 请求有效 |
| s1_ready | 输出 | 1 | 可以接收请求 |
| s1_op | 输入 | 4 | 1=MUL、2=MULH、3=MULHSU、4=MULHU、5=DIV、6=DIVU、7=REM、8=REMU |
| s1_word | 输入 | 1 | 32 位运算，输出符号扩展到 64 位 |
| s1_lhs / s1_rhs | 输入 | 64 | 操作数 |
| sn_valid | 输入 | 1 | 下游接收许可，沿用原模块命名 |
| sn_ready | 输出 | 1 | 结果就绪，沿用原模块命名 |
| sn_result | 输出 | 64 | 结果 |
| busy | 输出 | 1 | 模块占用 |
| remaining | 输出 | 6 | 距响应的剩余拍数，见下 |

PyMTL 组件本身自带额外的 `reset` 输入，此实现不使用它；仿真时必须通过
`rstn` 复位。`translate.py` 在翻译后检查并删除未使用的 `reset` 端口声明，
导出与原 RTL 相同的端口名称、方向和位宽。它不修改数据通路或状态机。

`remaining` 是原模块的观察用输出：`svsrcnew/MDU.sv` 为后端综合删掉了它，
但 Core 集成和既有单元测试仍在读该端口，因此 PyMTL 版本保留。其定义与原
版本一致：空闲时为 0，占用期间表示“距离 `sn_ready` 置起还有多少拍（含
响应拍）”，在响应拍为 1；由于位宽只有 6 位，除法路径起始的 67 拍取值被
饱和到 63（乘法 52 拍不需要饱和）。该输出不影响协议，也不参与运算。

## 运算阶段

状态编码与参考 `state_t` 枚举一致：

```text
IDLE -> PREP -> MUL_TERM -> MUL_SHIFT -> MUL_ACC -> (16 次) -> MUL_FINISH
                 -> RESULT -> RESPONSE
IDLE -> PREP -> DIV_RUN (64 次) -> DIV_FINISH -> RESULT -> RESPONSE
```

- 乘法：`PREP` 完成符号判断、绝对值、word 掩码；每个 16×16 部分积占
  `MUL_TERM`（选块并相乘）、`MUL_SHIFT`（按块索引做固定量级移位）、
  `MUL_ACC`（128 位累加）三拍，共 16 项；`MUL_FINISH` 单独做低半/高半选择
  与带符号修正（含低位非零造成的跨 64 位 borrow）。16×16 乘法操作数在
  PyMTL 中显式零扩展到 32 位，与参考一致。
- 除法：`DIV_RUN` 每拍 1 位恢复除法，共 64 拍；`DIV_FINISH` 单独完成商/
  余数符号修正与除零特例。不使用 `/` 或 `%`，也不缓存提前算好的商和余数。
- 输出：`RESULT` 生成寄存器化 `sn_result`，`RESPONSE` 等待握手，背压期间
  结果保持稳定。`sn_valid && sn_ready` 消费结果后释放 `busy`，该沿不能
  同时接收新请求。

接受请求后乘法 52 拍、除法/余数 68 拍到达响应（原实现分别为 2 拍和 31 拍）；
模块端口、指令编码、Core 集成方式以及未定义操作码的回退行为均未改变。
用 3000 条随机/边界指令对 `svsrc/core/MDU.sv` 与 `svsrcnew/MDU.sv` 做差分，
两者结果完全一致。

## 生成和验证

在仓库根目录运行：

```sh
python3 pysrc/core/MDU/translate.py --output-dir /tmp/pymtl-mdu-rtl
python3 pysrc/core/MDU/test_mdu.py --output-dir /tmp/pymtl-mdu-test
```

生成文件为输出目录中的 `MDU.v`，语法为 SystemVerilog。
Python 中可通过 `from pysrc.core.MDU import MDU` 导入模型。

测试先用独立算术参考检查原生 PyMTL 的结果、52/68 拍延迟、`remaining`
计数、W 符号扩展、除零、反压与复位，再把同一逐周期轨迹同时送给生成 RTL
和 `svsrcnew/MDU.sv`。比较不仅覆盖全部输出（含空闲与结果未就绪时的值），
还包括内部流水状态：`state`、`product`、`selected`、部分积与累加寄存器、
块索引、`groups`、除法的被除数/除数/余数/商寄存器以及操作数符号位。任一
拍不一致即失败。默认不指定测试输出目录时自动创建临时目录，保留轨迹及
构建日志。

最近一次结果（Python 3.12.9、PyMTL3 3.1.17、Verilator 5.040）：

```text
PASS: native PyMTL, 3806 transactions, 265383 cycles
PASS: native PyMTL == generated RTL == svsrcnew/MDU.sv, 265383 cycles (outputs + internal pipeline state)
```

与参考文件一样，`IDLE` 拍算出的部分操作数准备信号（`input_lhs_*` /
`input_rhs_*`）在参考 RTL 中也未被使用（参考文档的 lint 命令同样抑制
`UNUSEDSIGNAL`），生成 `MDU.v` 的检查命令为：

```sh
verilator --lint-only -Wall -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL \
  -Wno-UNUSEDPARAM -Wno-PINCONNECTEMPTY -Wno-VARHIDDEN -Wno-TIMESCALEMOD \
  -Wno-SYNCASYNCNET --top-module MDU MDU.v
```

测试中的 Verilator 构建另外抑制翻译器整数循环初值导致的 `WIDTHEXPAND`
和参考实例缺省端口连接的 `PINMISSING`。尚未运行综合工具进行门级综合。
