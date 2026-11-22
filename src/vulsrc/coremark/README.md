# VUL 原生 CoreMark 仿真速度测试

`vulsrc/CoreMarkMain.cpp` 是 VUL（VulCPP）模型的原生仿真驱动：它从环境变量
`COREMARK_BIN` 读取 10 轮裸机平坦二进制，在 128 KiB 镜像上执行，数据口始终 ready，
收到写入 `0x10000000` 的 `0x434f52454d41524b` 时结束，并打印与 RTL 驱动相同的
`COREMARK_SIM_RESULT` 行（含周期数、墙钟秒数与每秒仿真周期数）。

```bash
COREMARK_BIN=coremark/coremark/rv64im-baremetal/build/coremark.bin \
    bash vulsrc/coremark/run.sh                # 默认 release 配置（-O3）

COREMARK_BIN=... CONFIG=default bash vulsrc/coremark/run.sh   # -g -O2 对照
COREMARK_BIN=... CONFIG=debug   bash vulsrc/coremark/run.sh   # sanitizers
```

`run.sh` 先用 `vultools/vulsimgen` 生成模拟器再编译运行（生成约 2 秒、编译约 1 秒）；
`REBUILD=0` 复用已有构建。`make -C vulsrc/coremark run` 等价，但运行目录是
`vulsrc/coremark`，因此那里要用绝对 `COREMARK_BIN`。

## 构建配置

vulsimgen 会生成三个构建脚本，`CONFIG` 选择其一（各自使用独立的输出目录
`obj_dir/<config>`，避免 `-f` 重新生成时互相覆盖）：

| `CONFIG` | 生成的脚本 | 编译选项 | 产物 |
| --- | --- | --- | --- |
| `release`（默认） | `release.sh` | `g++ -std=c++20 -O3` | `CoreMarkMain_O3` |
| `default` | `build.sh` | `g++ -std=c++20 -g -O2` | `CoreMarkMain` |
| `debug` | `debug.sh` | `-g -O1 -fsanitize=address,undefined,leak ... -Werror` | `CoreMarkMain_debug` |

## 实测（同一台机器、同一镜像，best-of-3 以上）

```text
# release（-O3），best 0.375255986 s
COREMARK_SIM_RESULT cycles=4268106 wall_seconds=0.3752 cycles_per_wall_second=11373981
  instret=3681166 cpi=1.159444 branch_predictions=697943 branch_mispredictions=100218
  btb_hits=659610 branch_accuracy=0.856409 magic=0x434f52454d41524b

# default（-g -O2），best 0.398632539 s
COREMARK_SIM_RESULT cycles=4268106 wall_seconds=0.3986 cycles_per_wall_second=10706868
```

| 配置 | 整轮墙钟 | cycles/s |
| --- | --- | --- |
| release（-O3） | 0.375 s | **11,373,981** |
| default（-g -O2） | 0.399 s | 10,706,868 |

即 release 比 vulsimgen 默认的 `-g -O2` 快约 5.8%，10 轮 CoreMark 约 0.38 s。两种
配置的架构结果与 RTL 流程逐字段一致（周期数、退休数、CPI、分支预测计数与完成值），
因为 VUL 与 `svsrc/core` 描述的是同一套微架构；速度优势来自执行方式：VUL 是 C++ 功能
模型，没有 RTL 的逐沿调度开销。
