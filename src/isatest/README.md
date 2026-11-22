# RV64IMFD JSON 指令测试

本目录包含 132 份由 `generate_tests.py` 机械生成的 RV64IMFD 指令与流水线集成测试：63 份原 RV64IM 测试，以及覆盖 F/D 浮点访存、全部计算类别、FMA、转换、比较、分类、位搬运、可写 `f0`、浮点 CSR、动态舍入、异常标志和关键数据相关的测试。

每份 JSON 包含：

- `name`：被测试的指令助记符。
- `instructions`：从地址 0 开始装入的 32 位指令字字符串列表。
- `expected_instret`：到达检查点时应退休的指令数；控制流测试可能小于指令列表长度。
- `expected_registers`：完整的 `x0` 至 `x31` 期望内容，均为 64 位十六进制字符串。
- `expected_float_registers`：完整的 `f0` 至 `f31` 原始位型期望内容；单精度结果包含 NaN-boxing 高位。
- `expected_fflags`、`expected_frm`：测试结束时的浮点架构状态。
- `initial_memory`：可选的初始数据存储器字节，key 为字节地址。
- `expected_memory`：可选的期望数据存储器字节，用于验证 store。

运行器是 `vulsrc/Main.cpp`。生成并运行方式：

```bash
python3 isatest/generate_tests.py
vultools/vulsimgen -m vulsrc/Main.cpp -l vultools/vullib -o /tmp/rv64imfd_isatest -f
bash /tmp/rv64imfd_isatest/build.sh
ISATEST_DIR="$PWD/isatest" /tmp/rv64imfd_isatest/Main
```

`ISATEST_DIR` 是必需环境变量，可以是绝对或相对目录路径。运行器会按文件名顺序执行其中的所有 `.json` 文件；目录内其他文件会被忽略。
