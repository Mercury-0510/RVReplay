# RV32/RV64 编译选项设计

## 目的

通过编译选项选择 RV32IMA 或 RV64IMA，共用五级流水线、总线和设备代码。默认 RV64，暂不实现虚拟内存。

## 配置与实现

| 配置 | RV32 | RV64 |
| --- | --- | --- |
| CMake 选项 | `RISCV_XLEN=32` | `RISCV_XLEN=64` |
| ELF 与 ABI | ELF32 / ILP32 | ELF64 / LP64 |
| 普通移位量 | 低 5 位 | 低 6 位 |
| 原子操作 | `.W` | `.W`、`.D` |
| RV64 专属指令 | 产生非法指令异常 | 支持 `LD/SD/LWU` 和 W 类运算 |

- `core/xlen.h` 集中定义位宽、符号位和结果掩码。宿主存储统一使用 `uint64_t`，RV32 的架构结果截断为低 32 位。
- 指令机器码仍为 32 位；总线、设备和轨迹接口保持统一。
- 乘除法、CSR 计数器及中断原因最高位按 XLEN 处理；ELF 装载器按位宽选择字段布局，拒绝不匹配的镜像。
- 该选项选择客户机位宽，不改变宿主编译器位宽，也不支持运行时切换。

## 构建与镜像

```bash
# RV32
cmake -S . -B build-rv32 -DRISCV_XLEN=32
cmake --build build-rv32 -j

# RV64
cmake -S . -B build -DRISCV_XLEN=64
cmake --build build -j
```

建议使用独立构建目录，避免 CMake 缓存覆盖。仅允许选项值 `32`、`64`。

测试源码共用 `programs/testcode/*.S`。使用交叉工具链重编：

```bash
make -B -C programs/testcode XLEN=32
make -B -C programs/testcode XLEN=64
```

产物分别保存至 `programs/testcode/prebuilt/rv32/`、`prebuilt/rv64/`；其中 ELF 可直接运行，无需本机安装交叉工具链。裸二进制没有位宽标识，调用方须保证指令与构建匹配。

## 验证

RV32、RV64 的五组 CTest 均通过；两种位宽在轨迹开启和关闭时均已验证。`diff_smoke.elf` 的 33 条退休记录与对应位宽的 Spike 一致。
