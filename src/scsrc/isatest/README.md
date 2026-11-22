# SystemC RV64IMFD ISA 功能回归

参考 `svsrc/isatest/` 的结构，为 `scsrc/core` 的 SystemC 核提供同样的 ISA 功能验证：
同一套 `isatest/*.json` 用例、同一套 stdin 输入协议和同一份 JSON 结果格式，可以直接与
Verilator 版 SystemVerilog 核（以及 VUL 参考模型）做对拍。

```bash
make -C scsrc/isatest test      # 132 个 JSON 用例 + 定向流水线用例
make -C scsrc/isatest stress    # 同上，数据访存每次额外等待 3 拍
make -C scsrc/isatest compare   # 再与 svsrc 的 Verilator 核逐字段对拍（等待 0 / 3 拍）
```

需要 SystemC 3.0（默认 `SYSTEMC_HOME=/opt/systemc-3.0.2`）、C++17 编译器、make 和
Python 3.9+；`compare` 还需要先用 `make -C svsrc/isatest build` 构建参考核。

## 文件

| 文件 | 作用 |
| --- | --- |
| `main.cpp` | SystemC 测试驱动：`InstructionMemory` + `DataMemory` + `Core` + 时钟 + 结果监视器 |
| `run.py` | 加载 `isatest/*.json`，逐条检查架构期望值，可选 `--compare-core` 对拍 |
| `test_pipeline.py` | 定向流水线用例：预测器训练/冲刷、错误路径 store 抑制、停滞旁路、异常上下文 |
| `Makefile` | `build` / `test` / `stress` / `compare` / `clean` |

## 驱动结构

`main.cpp` 是完全的 SystemC 风格测试台，而不是“C++ 里手搓时钟”的循环：

* `InstructionMemory`：组合读出的 4096 字指令存储器，越界或非对齐取指立即报错终止；
* `DataMemory`：字节可寻址数据存储器，按 `wait_cycles` 逐拍推进 `valid/ready` 事务，
  在被反压期间检查请求是否保持稳定、是否被中途撤销，store 在事务被接受时提交一次；
  请求在**时钟低相位**采样，与 Verilator 驱动在 `clk=0` 求值、在下一边沿完成事务的
  相位一致（Core 的 `dmem_*` 是组合输出，若在上升沿采样会与它们竞争）；
* 时钟、复位与监视器都是 `SC_THREAD`，监视器在 `instret` 达到目标、周期数到上限或
  错误到达 WB 时停止仿真并按 `svsrc/isatest/main.cpp` 的格式打印结果 JSON；
* 顶层在 `sc_main` 中解析 stdin（`goal/limit/waits/ninst/nmem/nwatch` + 指令 + 内存 +
  watch 地址），把镜像直接写入两个存储器模块，然后调用 `sc_start()`。

## 覆盖范围

* `run.py`：`isatest/*.json` 全部 132 个 RV64IMFD 用例（整数、乘除、单/双精度浮点、
  转换、FMA、比较、访存、错误上下文），检查整数/浮点寄存器、`fflags`/`frm`、退休数、
  memory watch 字节和错误字段；`--filter f*.json` 可只跑浮点子集，`--memory-wait N`
  可加访存等待拍数。
* `test_pipeline.py`：循环用例断言 `cycles=43` 与预测器三元组 `10/3/9`（BTB+BHT 训练、
  误预测与冲刷），冲刷用例确认错误路径 store 不落盘，停滞用例覆盖 load-use 与
  “WB 在生产指令离开流水线前退休”的旁路情形，另有非法指令、非对齐 load/store/jump、
  非法动态舍入模式的错误码/PC/指令/值检查，以及“负偏移 `jal` + 条件退出”的前后向跳转
  回归（CoreMark 曾用它暴露 21 位立即数符号扩展少一位的问题）；四种访存等待
  （0/1/3/7）各跑一遍，参考核存在时每个定向用例都会与 SV 核逐字段对拍。
* `--compare-core`：把同一份激励同时喂给 SystemC 核和 `svsrc/isatest/obj_dir/VCore`，
  逐字段比对 `cycles`、`instret`、`fflags`、`frm`、错误上下文、预测器计数、两个寄存器堆
  与 watch 内存。

```
all RV64IMFD JSON tests passed on SystemC: 132/132 (memory wait=0)
all RV64IMFD JSON tests passed on SystemC: 132/132 (memory wait=0, cross-checked against .../VCore)
all RV64IMFD JSON tests passed on SystemC: 132/132 (memory wait=3, cross-checked against .../VCore)
SystemC pipeline training/flush/forwarding/error checks PASS (memory wait=0/1/3/7)
```

模块级单元测试（MDU / FDU / FPU，含 1366 条 VUL 向量回放）在 `../test` 目录。
