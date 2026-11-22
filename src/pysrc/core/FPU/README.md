# PyMTL FPU

`FPU.py` 与 `FPDivSqrt.py` 对应 `svsrcnew/FPU.sv` 与
`svsrcnew/FPDivSqrt.sv`，即经过后端时序优化（详见
`svsrcnew/FPU_MDU_800MHz_修改记录.md`）后的参考实现。数据通路只使用固定宽度
`Bits`、组合逻辑、寄存器和固定边界循环；不调用 Python 浮点计算或软件除法/
平方根。

与 `svsrc/core` 的原始 RTL 相比，参考实现把原来集中在 `COMPUTE` / `PACK`
两拍里的长组合链拆成逐拍状态：加减、乘法、融合乘加、转换、公共打包各自
独立成序列，256 位数据通路每拍只走一级浅逻辑。本实现逐状态、逐寄存器
对齐该 RTL，因此**外部协议和内部微架构（状态序列、寄存器边界、延迟）**
都与参考一致。

## 模块结构

| 文件 | 内容 |
| --- | --- |
| `FPU.py` | 顶层状态机与全部组合逻辑块，与 `svsrcnew/FPU.sv` 一一对应 |
| `FPDivSqrt.py` | 64 次恢复除法 / 逐位开方迭代核，与 `svsrcnew/FPDivSqrt.sv` 相同 |
| `common.py` | `Operand` / `Intermediate` 位结构、操作数解包、`RightJam` |
| `misc.py` | 比较、分类、搬移、min/max、符号注入等直通运算 |

PyMTL 的翻译器不支持在 `@update` 内调用普通 Python 函数，所以参考 RTL 里的
`decode_operand`/`right_jam`/`misc_calc` 现在是子模块，其余函数（规格化、
舍入、编码、特殊值选择）按参考中的 `always_comb` 块原样内联在 `FPU.py`
的多个 `@update` 里。位宽、符号语义（有符号比较统一用异或符号位实现）和
分段方式与参考保持一致。

## 接口与时序

导出端口与原模块同名、同方向、同位宽：

| 信号 | 方向 | 位宽 | 含义 |
| --- | --- | --- | --- |
| clk / rstn | 输入 | 1 | 时钟 / 低有效同步复位 |
| s1_valid | 输入 | 1 | 请求有效 |
| s1_ready | 输出 | 1 | 空闲，可以接收请求 |
| s1_inst | 输入 | 32 | 指令编码 |
| s1_rs1 / s1_rs2 / s1_rs3 | 输入 | 64 | 原始操作数位模式 |
| s1_frm | 输入 | 8 | 动态舍入模式 |
| sn_valid | 输入 | 1 | 下游接收许可，沿用原命名 |
| sn_ready | 输出 | 1 | 已存储的结果有效，沿用原命名 |
| busy | 输出 | 1 | 有未完成或未消费的请求 |
| sn_result | 输出 | 64 | 结果；单精度浮点结果按原规则 NaN boxing |
| sn_fflags | 输出 | 5 | NV、DZ、OF、UF、NX |

单指令阻塞协议与原实现完全相同：

1. 只有 `IDLE` 且 `s1_ready=1` 时接受新请求。
2. 占用期间 `busy=1`、`s1_ready=0`，不接受重叠请求。
3. `sn_ready=1` 后 `sn_result` / `sn_fflags` 在反压下保持不变。
4. 只有 `sn_valid && sn_ready` 完成握手后才回到 `IDLE`。

## 状态序列

状态编码与参考 `state_t` 枚举完全一致（`state` 为 7 位，`IDLE=0` …
`ITERATE=60`），因此比较脚本可以逐拍对比两者的 `state`。

```text
IDLE -> COMPUTE ->  ADD_PREP -> ADD_SCALE -> ADD_ALIGN -> ADD_SHIFT -> ADD_CMP
                    -> ADD_SUM0..5 -> PACK_IN ... -> RESPONSE
                 ->  MUL_PRODUCT -> (MUL_TERM -> MUL_SHIFT -> MUL_ACC_LO ->
                                     MUL_ACC_HI) x16 -> MUL_DONE -> PACK_IN ...
                 ->  FMA_PRODUCT -> (分块乘 3 拍 x16) -> MUL_DONE -> FMA_SPECIAL
                    -> FMA_SCALE0/1 -> FMA_ALIGN_P/C -> FMA_CMP -> FMA_SUM0..5
                 ->  CVT_PREP -> CVT_SHIFT -> CVT_GS -> CVT_RND -> CVT_RND_HI
                    -> CVT_LIMIT -> PACK_IN ...
                 ->  DIV_PRESPEC0/1 -> DIV_START -> ITERATE -> PACK_IN ...
                 ->  PACK_IN -> PACK_LOD -> PACK_EXP -> PACK_S0 -> PACK_SHIFT
                    -> PACK_SHIFT_1/2/4/8/16/32/64/128 -> PACK_S2 -> PACK_S3
                    -> PACK_S3_HIGH -> PACK_S4 -> PACK_S5 -> RESPONSE
```

与参考一致的关键实现细节：

- 53×53 有效数乘法按 16 位块拆分，每拍只做一次 16×16 乘法、一次带寄存量的
  移位和一次 106 位累加；累加再按 `[52:0]` / `[105:53]` 两拍完成，低半
  53 位加法的真实进位在 `MUL_ACC_LO` 寄存，供 `MUL_ACC_HI` 吸收。
- 256 位加/减按 128/64/32/16/8/8 位分段逐拍完成，使用寄存后的
  `add_sum_sel_q` / `fma_sum_sel_q`；减法按补码 `a + ~b + 1` 展开，段间
  进位/借位通过 `add_sum_carry_q` / `fma_sum_carry_q` 逐拍传递，且同一拍内
  相邻段直接级联。
- 公共打包路径：最高有效位检测用 16 个 16 位块局部优先 + 树状合并（不使用
  256 位串行优先链）；规格化右移按 1/2/4/8/16/32/64/128 逐拍消费移位量，
  guard 固定取本拍移出域最高位、低位与上一拍 guard 合入 sticky；舍入加法
  先加低 32 位、下一拍仅在低 32 位进位时更新高位；移位量绝对值 ≥ 256 时
  不再进入移位级，而是在 `PACK_S2` 按原单拍打包器的定义给出
  `rounded=0` 与相应的 guard/sticky。
- 浮点转整数按 `CVT_SHIFT -> CVT_GS -> CVT_RND -> CVT_RND_HI -> CVT_LIMIT`
  分拍完成；sticky 用逐位反转后的右移实现（等价于原
  `magnitude << (257-shift)`，且避免正向大左移）；word 结果在取反后统一
  符号扩展到 64 位。
- 除法/开方特判结果先进 `DIV_PRESPEC0/1` 再拼 `computed`，迭代核
  `FPDivSqrt` 的请求接口与参考等价。
- 复位只清除参考中同样被清除的寄存器；其余寄存器保持原值（它们在读取前
  一定先被写入），因此复位时刻的残留状态也与参考一致。

## 延迟

以“接受请求的时钟沿之后，`sn_ready=1` 被置起前的拍数”计（与
`test_fpu.py` 中的检查一致）：

| 路径 | 延迟 |
| --- | ---: |
| 加/减（非特判） | 31 |
| 加/减（特判：NaN/无穷/零） | 21 |
| 乘法（非特判） | 86 |
| 乘法（特判） | 21 |
| FMA（非特判 / 特判） | 98 / 21 |
| 除法、开方（有限非零） | 87 |
| 除法、开方（特判直通） | 22 |
| 浮点转整数 | 26 |
| 格式转换、整数转浮点 | 21 |
| 比较/分类/搬移/min-max/符号注入 | 20 |

## 与 `svsrc/core/FPU.sv` 的语义一致性

`svsrcnew/FPU.sv` 为缩短关键路径重写了公共打包、分块乘法累加和转换路径，
初版与原始 RTL / VUL 浮点模型并不等价（用仓库自带的
`svsrc/test/obj_dir/fpu_vectors.txt` 实测有 226 条不一致）。这些实现缺陷
已经修复到 RTL 与本模型两侧：

| 缺陷 | 修复 |
| --- | --- |
| 分块乘法累加用 `mul_term_shifted_q[52]` 当进位，而非低半 53 位加法的真实进位 | `MUL_ACC_LO` 寄存真实进位，`MUL_ACC_HI` 使用它 |
| 256 位加减分段计算时丢掉了段间进位/借位 | 段间进位寄存器 + 同拍内相邻段级联，减法用补码形式 |
| 规格化移位量 ≥ 256 时所有移位级被跳过，幅度直接透传 | `PACK_S2` 对该情形按原定义给 `rounded=0` 和对应 guard/sticky |
| 转换路径 sticky 用“字节反转 + 右移”，对非 8 位对齐的移位会混入 guard 以上的位 | 改为逐位反转，并按 `257-shift` 右移 |
| word 结果在负值时未取反/未符号扩展 | 取反后统一符号扩展（含饱和编码） |
| `ADD` 路径对 `b==0` 直通时无条件翻转 b 的符号 | 仅在真正做减法时翻转 |

修复后，`svsrcnew/FPU.sv`、`svsrc/core/FPU.sv` 与本 PyMTL 模型三方一致：

| 检查 | 结果 |
| --- | ---: |
| 仓库自带 VUL 向量（1366 条） | `svsrc/core` 0 失败、`svsrcnew` 0 失败、本模型 0 失败 |
| 随机差分（`svsrc/core` vs `svsrcnew`，含极值/次正规数） | 95000 笔指令 0 差异 |

`test_fpu.py --vectors` 在给出向量文件时会把其中的结果与异常标志作为
架构级 golden 检查（向量里的延迟列属于原分拍方式，不再比较），同时仍把
`svsrcnew` 作为逐拍对比对象。

`FPDivSqrt` 迭代核的端口在 `svsrcnew` 中删去了调试用 `busy` 输出。PyMTL 的
`FPDivSqrt` 仍保留该输出（模块本身不在本次改动范围内），FPU 内部实例不
使用它；测试中的子模块对比只比较两者共有的信号与全部内部寄存器。

## RTL 导出与复位边界

```sh
python3 pysrc/core/FPU/translate.py --output-dir /tmp/pymtl-fpu-rtl
python3 pysrc/core/FPU/translate.py --top FPDivSqrt --output-dir /tmp/pymtl-divsqrt-rtl
```

`FPU.v` 是自包含的 SystemVerilog，包含全部子模块；使用顶层 FPU 时只需编译
它，不要再同时编译独立导出的 `FPDivSqrt.v`。Python 导入方式为
`from pysrc.core.FPU import FPU, FPDivSqrt`。

PyMTL 自动添加的 `reset` 输入不被本实现使用，仿真应驱动 `rstn`。导出脚本
移除顶层多余的 `reset` 端口并将内部该信号接零。

**PyMTL 原生 `update_ff` 只在时钟沿更新。** 因此原生仿真不模拟
`FPDivSqrt` 在时钟沿之间的异步复位；导出脚本只把该子模块生成的寄存器块
敏感沿扩展为 `posedge clk or negedge rstn`（与参考相同），复位分支、复位值
和计算逻辑仍完全来自 PyMTL。脚本会检查目标模块与寄存器块的匹配数量。

## 验证

```sh
# 独立可运行：定向结果、延迟、反压、逐周期三方比较
python3 pysrc/core/FPU/test_fpu.py --output-dir /tmp/pymtl-fpu-test

# 额外加载已有 VUL 回归向量作为激励
python3 pysrc/core/FPU/test_fpu.py --output-dir /tmp/pymtl-fpu-test \
  --vectors svsrc/test/obj_dir/fpu_vectors.txt
```

所有构建文件、轨迹与日志写入指定目录；不指定目录时自动创建 `/tmp` 临时
目录。原始 SV 只读，测试用的重命名副本放在临时目录。需要 PyMTL3、
Verilator 和 C++ 编译器。

测试包含：

- 29 条手算定向结果（S/D 加减乘除、开方、四种 FMA 符号组合、格式/整数
  转换、比较、分类、min/max、搬移、舍入模式回退）与按运算类别检查的延迟。
- `--vectors` 给出的 VUL 回归向量按架构结果与异常标志逐条检查。
- 原生 PyMTL 逐周期轨迹同时回放给生成 RTL 和 `svsrcnew` 参考 RTL，比较
  全部输出、顶层 `state` 以及内部流水寄存器（`computed`、`add_sum`、
  `mul_accum`、FMA 对齐/求和、`pack_*`、`cvt_*`、`div_spec_*` 和
  `FPDivSqrt` 的全部迭代寄存器），任意一拍不一致即失败。
- 忙时持续输入、消费沿输入拒绝、输出反压、特判与迭代路径的随机激励，
  以及普通阶段、每个迭代阶段与结果等待状态下的复位。
- 独立 `FPDivSqrt` 用 Python 大整数除法与 `math.isqrt` 作为**测试参考**
  （这些软件运算不在硬件模型中），并做同样的逐周期对比。
- `test_reset.cpp` 在时钟高/低电平分别断言复位，比较生成子模块与参考子模块
  的即时响应。

最近一次结果（Python 3.12.9、PyMTL3 3.1.17、Verilator 5.040），默认参数：

```text
PASS: 29 directed operations in native PyMTL
PASS: 1936 FPU transactions, stalls and stage resets
PASS: FPU native trace, 91063 cycles
PASS: FPU native == generated RTL == reference RTL, 91063 cycles (outputs, state and pipeline registers)
PASS: FPDivSqrt native trace, 16560 cycles
PASS: FPDivSqrt native == generated RTL == reference RTL, 16560 cycles (outputs, state and pipeline registers)
PASS: 268 asynchronous reset assertions at both clock levels
```

加 `--vectors svsrc/test/obj_dir/fpu_vectors.txt` 时，1366 条向量同时作为
激励和架构级 golden 检查：

```text
PASS: 1366 supplied reference vectors in native PyMTL
PASS: 2122 FPU transactions, stalls and stage resets
PASS: FPU native == generated RTL == reference RTL, 128558 cycles
```

生成的 `FPU.v` 用与参考相同的抑制集合（外加翻译器整数循环初值导致的
`WIDTHEXPAND`）检查，无锁存器、组合环等告警：

```sh
verilator --lint-only -Wall -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL \
  -Wno-UNUSEDPARAM -Wno-PINCONNECTEMPTY -Wno-VARHIDDEN -Wno-TIMESCALEMOD \
  -Wno-SYNCASYNCNET -Wno-WIDTHEXPAND --top-module FPU FPU.v
```

（`UNUSEDSIGNAL` 对应参考中也存在的未使用信号，`SYNCASYNCNET` 对应
`FPDivSqrt` 的异步复位；两者在参考文档的 lint 命令里同样被抑制。）
尚未运行门级综合。
