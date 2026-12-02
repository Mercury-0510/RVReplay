# RV32/RV64 构建选项

## 目的

通过编译选项选择 RV32IMA 或 RV64IMA，共用五级流水线、总线和 16550 UART 设备代码。默认 RV64，支持 Bare 与 [Sv39 分页](sv39.md)；RV32 仅支持 Bare。

## 配置与实现

| 配置 | RV32 | RV64 |
| --- | --- | --- |
| CMake 选项 | `RISCV_XLEN=32` | `RISCV_XLEN=64` |
| ELF 与 ABI | ELF32 / ILP32 | ELF64 / LP64 |
| 普通移位量 | 低 5 位 | 低 6 位 |
| 原子操作 | `.W` | `.W`、`.D` |
| 地址转换 | Bare，`satp=0` | Bare / Sv39，ASIDLEN=0，分离 I-TLB 和 D-TLB |
| RV64 专属指令 | 产生非法指令异常 | 支持 `LD/SD/LWU` 和 W 类运算 |

- [core/xlen.h](../src/riscvsim/core/xlen.h) 集中定义位宽、符号位和结果掩码。整数寄存器的宿主存储统一使用 `uint64_t`，RV32 的架构结果截断为低 32 位。
- 指令机器码仍为 32 位；总线、设备和轨迹接口保持统一。
- 乘除法、CSR 计数器及中断原因最高位按 XLEN 处理；ELF 装载器按位宽选择字段布局，拒绝不匹配的镜像。
- 该选项选择客户机位宽，不改变宿主编译器位宽，也不支持运行时切换。

## 构建与镜像

构建使用 [README 中的 CMake 模板](../README.md#构建)，将 `RISCV_XLEN` 设为 `32` 或 `64`，其他值会被拒绝。可以在同一目录重新配置并编译；需要同时保留两种模拟器时使用不同目录。

客户机示例源码位于 `programs/testcode/*.S`，UART 回显、内核中断调度演示及六组通用差分程序共用两种位宽，`diff_sv39.S` 仅构建 RV64；退出代码由 `diff_common.h` 提供。使用 RISC-V 交叉工具链重编（默认前缀为 `riscv64-unknown-elf-`，可用 `CROSS` 覆盖）：

```bash
make -B -C programs/testcode XLEN=32
make -B -C programs/testcode XLEN=64
```

Makefile 分别选择 `-march=rv32ima_zicsr -mabi=ilp32` 和 `-march=rv64ima_zicsr -mabi=lp64`，产物保存至 `programs/testcode/prebuilt/rv32/`、`prebuilt/rv64/`。其中 ELF 可用对应位宽的模拟器直接运行，无需本机安装交叉工具链。裸二进制没有位宽标识，调用方须保证指令与构建匹配。

## 验证

RV32/RV64 × `ENABLE_TRACE=ON/OFF` 的四种配置通过八组 CTest。需要运行测试时设 `BUILD_TESTING=ON`，执行 `ctest --test-dir <构建目录> --output-on-failure`；中断和时间寄存器的位宽约定见 [内核中断](interrupts.md)。VirtIO 的 DMA 地址独立使用 64 位，设备测试覆盖两种构建；固定 xv6 使用 RV64，启动方法见 [启动验收](xv6-console.md)。

`diff_smoke.elf` 在 `test_done` 停止时应有 33 条退休记录。`spike_compare.py --suite` 会按模拟器位宽运行差分：RV32 六组，RV64 七组，覆盖整数指令、CSR、原子操作、异常、特权切换、可控机器定时中断和 RV64 的 Sv39；详见 [轨迹工具](../tools/README.md#提交结果差分spike)。
