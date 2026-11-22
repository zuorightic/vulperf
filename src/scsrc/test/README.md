# scsrc 模块级单元测试

针对 `scsrc/core` 中多周期单元的 SystemC 单元测试。ISA 级别的功能验证与
SystemVerilog 对拍在 `../isatest`（`make -C scsrc/isatest test|stress|compare`）。

所有测试都是 SystemC 风格测试台（`SC_MODULE` + `SC_THREAD` 时钟、`SC_NS` 相位），
在时钟低相位驱动输入、在低相位采样输出，因此可以断言精确的响应拍数，而不只是最终值。

```bash
make -C scsrc/test test          # MDU、FDU、FPU 单元测试
make -C scsrc/test fpu-vectors   # 追加回放 1366 条 VUL FPU 差分向量
```

## 覆盖内容

* `test_mdu.cpp`（[MDU.h](../core/MDU.h)）—— 乘法 2 拍、除法/取余 32 组的精确响应 age
  （2 / 31）、`remaining` 逐拍递减、busy 期间拒绝新输入、输出反压保持、复位、W 操作
  符号扩展；2600 组定向+随机操作与 C++ 参考算术逐一比对。
* `test_fdu.cpp`（[FPDivSqrt.h](../core/FPDivSqrt.h)）—— 浮点除法/开方有效数单元：
  64 次迭代延迟（响应 age 65）、握手、反压保持、符号透传；250 组归一化有效数用
  **独立参考模型**校验结果——128 位整数除法（`floor(a·2⁶⁴/b)` 与余数 sticky 位）和
  128 位逐位开方（`floor(√radicand)` 与残差 sticky 位），而不是把 RTL 循环再抄一遍。
  输入契约与 `FPU.h` 一致：有效数归一化在 `[2^52, 2^53)`。
* `test_fpu.cpp`（[FPU.h](../core/FPU.h)）—— 30 个定向事务（加减乘、除法/开方、四种
  FMA 符号组合、转换、比较/分类、NaN 装箱、动态舍入、除法中复位）断言精确延迟
  （普通/直通 3 拍，有限除法/开方 68 拍）、占用期间拒绝新请求、3 拍输出反压；
  另外回放 `svsrc/test/obj_dir/fpu_vectors.txt` 的 1366 条 VUL 差分向量的结果、
  异常标志与响应延迟。

## 说明

* `fpu-vectors` 需要先由 `make -C svsrc/test fpu_differential` 生成向量文件；
  路径可用 `VECTORS=<path>` 覆盖。
* ISA 用例的差分结论见 `../isatest/README.md`（132 个 JSON 用例 + 8 个定向用例，
  在访存等待 0/1/3/7 拍下与 Verilator 版 SV 核逐字段一致）。
