# VulPerf

本项目用于对 [**VulSim 工具链**](https://github.com/meng-cz/vulsim) 进行性能测试，包含使用五种硬件建模语言实现的 RV64GC 五级裸流水线模型，以及用于正确性验证和性能测试的工作负载。

目前项目代码已整合，但一键运行脚本尚未整理完成。运行测试时，仍需进入各模型对应的子目录，分别执行 ISA 测试和 CoreMark 测试脚本；具体用法请参考各子目录的说明与脚本。

## 代码结构

主要代码位于 `src/` 目录下：

| 目录 | 内容 |
| --- | --- |
| `src/chsrc/` | Chisel 实现的模型与测试驱动 |
| `src/pysrc/` | PyMTL 实现的 RV64GC 五级裸流水线模型 |
| `src/scsrc/` | 可综合SystemC 实现的 RV64GC 五级裸流水线模型 |
| `src/svsrc/` | SystemVerilog 实现的 RV64GC 五级裸流水线模型 |
| `src/vulsrc/` | VUL 实现的 RV64GC 五级裸流水线模型 |
| `src/isatest/` | 用于验证模型正确性的 ISA 测试用例 |
| `src/coremark/` | 修改了汇编入口和程序退出机制的 CoreMark 裸机工作负载 |

上述五个模型目录下均提供运行 ISA 测试与 CoreMark 的脚本，当前需要分部分独立运行各项测试。

## 整理进度

- 项目代码已整合。
- 一键运行脚本仍在整理。
- 后端布线脚本仍在整理。

## 第三方项目引用

CoreMark 的上游来源与原始 commit 记录见 [src/coremark/UPSTREAM.txt](src/coremark/UPSTREAM.txt)，其许可证和版权声明保留在源码中，许可证见 [LICENSE.md](src/coremark/coremark/LICENSE.md)。
