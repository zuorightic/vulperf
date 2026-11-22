# PyMTL 原生 CoreMark 仿真速度测试

`main.py` 是 `svsrc/coremark` 的 PyMTL 原生仿真对应实现：从环境变量
`COREMARK_BIN` 读取同样的 10 轮裸机平坦二进制，用与 RTL 流程相同的存储模型和 MMIO
完成机制跑在 `pysrc/core/Core` 上，并测量 PyMTL **原生 Python 仿真**的执行速度。

```bash
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
    bash pysrc/coremark/run.sh --max-cycles 20000

# 校验（合成完成镜像 + 真实镜像前缀与 RTL 逐字段对拍）
python3 pysrc/coremark/test_coremark.py
```

`run.sh` 会先把相对镜像路径解析成绝对路径再切换目录；也可以直接调用
`python3 pysrc/coremark/main.py`。`make -C pysrc/coremark run` 在包目录内执行，
那里的相对路径要按该目录或绝对路径给出。

## 环境变量

| 变量 | 默认 | 含义 |
| --- | --- | --- |
| `COREMARK_BIN` | 必填 | 10 轮平坦镜像，1..131072 字节，从地址 0 加载 |
| `COREMARK_MAX_CYCLES` | 20000 | 仿真周期预算，0 表示不限 |
| `COREMARK_MAX_SECONDS` | 0 | 墙钟预算（秒），0 表示不限 |
| `COREMARK_PROGRESS` | 0 | 每 N 个周期向 stderr 打印一次进度 |
| `COREMARK_TOTAL_CYCLES` | 4268106 | 推算整轮耗时的参考周期数（该镜像的 RTL 实测值） |

## 存储模型与完成机制（与 RTL 流程一致）

* 指令与数据是两份独立镜像：数据尾部清零，指令尾部填 NOP，加载方式与
  `svsrc/coremark/main.cpp`、`scsrc/coremark/main.cpp` 完全相同。
* 数据口始终 ready，按小端提供 64 位读取，写按字节掩码提交一次。
* 向 `0x10000000` 写 `0x434f52454d41524b`（`COREMARK`）且写掩码为 `0xff` 表示完成；
  完成值错误、越界或非对齐访问、核异常都报错退出，镜像缺失/不可读返回状态 2。
* 计时只覆盖复位释放到完成写被接受的仿真循环，不含镜像加载与复位。

输出一行 `PYMTL_COREMARK_SIM_RESULT`（字段与 RTL 驱动对齐，另加 `completed` 标志）；
未跑完时额外向 stderr 打印 `PYMTL_COREMARK_PROGRESS`，含当前 PC、已退休指令数、周期预算
以及按当前速度推算的整轮耗时。预算用尽的未完成运行以状态 0 结束（它本身就是一次测速），
只有在“预算不限却仍未完成”时才返回非零。

## 实测（同一台机器、同一镜像，10 轮 = 4,268,106 周期）

| 流程 | 速度 | 整轮耗时 |
| --- | --- | --- |
| PyMTL 原生仿真（本目录） | **约 490 cycles/s** | 约 8,800 s（≈2.4 小时） |
| VUL 原生仿真（`vulsrc/coremark`，release 配置 `-O3`） | 约 11,374,000 cycles/s | 约 0.375 s |
| PyMTL 生成 RTL + Verilator | 约 2,276,000 cycles/s | 约 1.9 s |
| 手写 SV RTL + Verilator（`svsrc/coremark`） | 约 2,390,000 cycles/s | 约 1.8 s |
| SystemC 镜像（`scsrc/coremark`，PGO 构建） | 约 787,000 cycles/s | 约 5.4 s |

也就是说原生 PyMTL 比同一份 PyMTL 模型翻译成 Verilog 后跑 Verilator 慢约 4,600 倍。
原因是执行模型：Verilator 把设计编译成静态调度的 C++ 循环，而 PyMTL 原生仿真每个周期都
要用 Python 重新求值**所有** `@update` 块（本设计每周期还要评估 FPU 的 256 位
packer/算术），每个周期还有多次 `sim_eval_combinational()` 调用与一次 `sim_tick()`。
`DefaultPassGroup` 默认已关闭波形、文本波形与 line trace，因此这里的 490 cycles/s 是
PyMTL 原生仿真“干净配置”的速度，而不是被调试插桩拖慢后的数字。

## 校验

`test_coremark.py` 做两项检查，都对拍手写 SV RTL：

* **完成路径**：合成一个 17 条指令的镜像，用移位拼出 `0x434f52454d41524b` 并写入
  `0x10000000`，在原生 PyMTL 里跑到完成，与 Verilator 版 CoreMark 驱动
  （`svsrc/coremark`，支持 MMIO）比较周期数、退休数与 magic 值——两者完全一致
  （本机：`cycles=20 instret=16`）。这一步也顺带验证了镜像加载与始终 ready 的存储模型。
* **真实镜像前缀**：把 10 轮 CoreMark 镜像跑 3000 / 8000 个周期，与同一窗口的 RTL
  参考实现（`rtl_prefix.cpp`，128 KiB 内存 + MMIO，带周期上限）逐字段比较：周期数、
  退休数、32 个整数/浮点寄存器、`fflags`/`frm`、错误上下文和预测器计数全部一致。
  同一窗口还能直接读出两种流程的速度比（原生约 487 cycles/s vs Verilator 约 82 万
  cycles/s）。

注意 `svsrc/isatest` 的驱动只建模 64 KiB 内存，而 CoreMark 的栈位于 128 KiB 顶部，
因此前缀对拍用的是本目录自带的 `rtl_prefix.cpp`（同样复用未修改的 `svsrc/core` RTL）。

尚未运行的部分：没有做“原生 PyMTL 跑完整 10 轮”的端到端实测（需要约 2.4 小时），
完整轮次的正确性由 `pysrc/core/Core/test_core.py` 的 141 个 ISA/定向用例三方对拍
以及上面的完成路径检查共同覆盖。
