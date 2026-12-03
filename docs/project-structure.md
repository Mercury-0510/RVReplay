# 项目目录与代码导读

项目按 CPU 核心、系统设备、客户机程序、验证工具和文档组织。源码与需要随源码维护的客户机镜像放在仓库内，编译和运行产物统一放在 `build/`、`out/`。

## 顶层目录

```text
riscv-sim/
├── CMakeLists.txt             宿主模拟器、库和 CTest 的构建入口
├── README.md                  构建、运行和文档导航
├── src/riscvsim/              宿主机运行的模拟器 C 代码
│   ├── main.c                 装载程序、创建设备、运行、输出结果与清理
│   ├── cli.c / cli.h          命令行与参数检查
│   ├── core/                  CPU、五级流水线、CSR、MMU
│   ├── system/                机器接线、物理总线、装载器和设备
│   └── utils/                 逐拍轨迹
├── programs/                  在模拟器里执行的客户机程序
│   ├── testcode/              汇编示例、链接脚本与交叉编译 Makefile
│   │   └── prebuilt/          随源码维护的 rv32/rv64 ELF 镜像
│   └── xv6/                   固定 xv6 版本的补丁
├── tests/                     C 与 Python 回归代码
├── tools/                     轨迹处理、差分与真实 xv6 验收脚本
├── docs/                      设计、术语、进度与复现说明
├── build/                     当前 CMake 配置与宿主编译产物，不纳入版本控制
└── out/                       客户机源码、运行磁盘与验证结果，不纳入版本控制
```

本地若存在 `marss-riscv/`，它是参考项目目录，不参与本项目的 CMake 构建，也不是必需依赖。`.vscode/` 等是本地编辑器配置，`.git/` 是版本控制元数据。

## CPU 核心：core/

| 文件 | 职责 |
| --- | --- |
| [core.c / core.h](../src/riscvsim/core/core.c) | 核心初始化、逐周期运行、阶段推进与中断边界 |
| [cpu_state.h](../src/riscvsim/core/cpu_state.h) | 通用寄存器、CSR、特权级、时间和陷阱状态 |
| [cpu_latches.h](../src/riscvsim/core/cpu_latches.h) | 阶段间传递的指令、操作数、结果和异常信息 |
| [core_internal.h](../src/riscvsim/core/core_internal.h) | 核心内部阶段接口与辅助函数 |
| [fetch.c](../src/riscvsim/core/fetch.c) | 取指、取指地址转换与故障检查 |
| [decode.c](../src/riscvsim/core/decode.c) | 指令识别、合法性检查、操作数读取与相关停顿 |
| [execute.c](../src/riscvsim/core/execute.c) | 算术、分支、访存地址计算及多周期乘除法 |
| [memory.c](../src/riscvsim/core/memory.c) | MEM 阶段的访存对齐、地址转换和权限探测 |
| [commit.c](../src/riscvsim/core/commit.c) | WB 提交、实际普通访存、CSR 操作、陷阱与返回 |
| [atomic.c](../src/riscvsim/core/atomic.c) | AMO、LR/SC 和保留集失效 |
| [mmu.c / mmu.h](../src/riscvsim/core/mmu.c) | Sv39 页表遍历、权限、A/D 和转换错误 |
| [csr.c / csr.h](../src/riscvsim/core/csr.c) | CSR 语义、PMP、计数器访问和中断选择 |
| [opcodes.h](../src/riscvsim/core/opcodes.h) | 指令编码常量 |
| [xlen.h](../src/riscvsim/core/xlen.h) | RV32/RV64 的位宽、掩码和截断约定 |

五个逻辑阶段分别是 IF 取指、ID 译码、EX 执行、MEM 访存和 WB 写回。普通设备读写在提交时生效，避免被冲刷的指令产生副作用；原子操作采用阻塞的 MEM 路径。详细时序以各模块实现和专题文档为准。

## 系统与设备：system/

| 文件 | 职责 |
| --- | --- |
| [machine.c / machine.h](../src/riscvsim/system/machine.c) | 连接 CPU、设备时间与中断；每周期推进机器；连接 DMA 保留集失效回调 |
| [memory.c / memory.h](../src/riscvsim/system/memory.c) | 分配物理 RAM、识别地址区域、探测总线访问、分发 MMIO 与释放设备 |
| [loader.c / loader.h](../src/riscvsim/system/loader.c) | 解析 ELF、装载段和查询符号 |
| [uart.c / uart.h](../src/riscvsim/system/uart.c) | 16550 寄存器、接收队列、宿主终端和设备中断 |
| [timer.c / timer.h](../src/riscvsim/system/timer.c) | `mtime`、`mtimecmp` 和机器定时器电平 |
| [plic.c / plic.h](../src/riscvsim/system/plic.c) | 设备中断的优先级、使能、领取与完成 |
| [virtio.c / virtio.h](../src/riscvsim/system/virtio.c) | VirtIO 块设备、队列、物理 RAM DMA 和磁盘文件后端 |

两个 `memory.c` 的分工如下：

- `core/memory.c` 属于 CPU 流水线，处理“这条访存指令应如何访问”。
- `system/memory.c` 属于物理系统，处理“这个物理地址对应 RAM 还是哪个设备”。

`utils/trace.c / trace.h` 将逐拍流水线状态和架构事件写入 RVT 压缩轨迹，供回放和 Spike 差分使用。`ENABLE_TRACE` 控制是否编译采集支持。 [RVT 文件格式](trace-format.md)

## 运行关系与构建目标

```text
main / CLI
    → 装载：main 处理原始镜像，loader 解析并装载 ELF
    → VirtIO：按需连接独立磁盘镜像
    → machine：连接 CPU、物理总线、时间与中断
        → core：逐周期执行指令
            → MMU：将 VA 转成 PA
            → SimBus：访问 RAM / UART / 定时器 / PLIC / VirtIO
```

`SimMemory` 管理 RAM 和设备状态，`SimMachine` 借用它并保存 CPU、流水线状态。`SimBus` 提供物理访问接口，使核心不依赖具体设备。分页和 CPU 访问使用这条接口，VirtIO DMA 则使用受边界检查的物理 RAM 视图。

CMake 将核心编为 `riscv_core`，物理内存与设备编为 `sim_memory`，机器接线编为 `sim_machine`，最后由 `sim` 可执行文件连接。客户机 `.S` 程序使用单独的 RISC-V 交叉工具链编译，不作为宿主 CMake 的普通 C 目标。

## 客户机程序与验证入口

| 位置 | 用途 |
| --- | --- |
| `programs/testcode/diff_*.S` | 整数、CSR、原子操作、陷阱、模式切换、定时中断与 RV64 Sv39 客户机 |
| `programs/testcode/uart16550_echo.S` | UART 基本回显 |
| `programs/testcode/kernel_interrupt.S` | 定时转发、最小任务切换和 UART 接收中断演示 |
| `programs/testcode/diff_common.h` | 客户机通过/失败与 HTIF 退出公共代码 |
| `programs/testcode/link.ld` | 客户机内存布局与链接入口 |
| `programs/testcode/Makefile` | 按 XLEN 重编预编译 ELF |
| `programs/xv6/rv64ima.patch` | 固定 xv6 的 ISA/ABI 与现代 VirtIO 特性协商补丁 |
| `programs/xv6/prebuilt/` | 可直接使用的 xv6 内核、初始文件系统镜像和许可证 |
| `tests/test_*.c` | 七组 C 回归：核心、设备、系统、装载、分页、中断和 VirtIO |
| `tests/test_tools.py` | Python 工具与模拟器 CLI 回归，第八组 CTest |
| `tools/disasm.py` | 从命令行反汇编 ELF 或裸镜像 |
| `tools/trace_view.html` | 在浏览器导入逐拍轨迹，离线回放 CPU 状态 |
| `tools/trace_codec.js` / `tools/trace_codec.py` | 为浏览器回放和 Spike 差分解码 RVT |
| `tools/riscv_disasm.js` | 浏览器反汇编与共用指令表 |
| `tools/spike_compare.py` | 架构事件与 Spike 差分 |

`prebuilt/rv32/` 和 `prebuilt/rv64/` 中的 ELF 是有意随源码维护的客户机镜像。它们让普通构建不依赖交叉工具链；修改对应汇编后应重编并同步维护，不能按临时构建文件清理。

## 本地产物与清理规则

| 目录 | 内容与维护方式 |
| --- | --- |
| `build/` | 当前宿主编译配置，可日常复用；重新创建时需要重新运行 CMake |
| `out/spike/rv32/`、`out/spike/rv64/` | 按用例保存差分轨迹与结果，重复运行更新原目录 |
| `out/xv6/` | 固定提交的第三方源码、内核与原始 `fs.img`；不是模拟器自身源码 |
| `out/xv6-run/` | 可写运行磁盘副本和历史验收日志。启动脚本为每次运行创建 `session.*` 目录 |
| `out/xv6-logs/` | 启动阶段、QEMU 对照及需保留的超时记录 |
| `__pycache__/`、`.o`、临时构建目录 | 可重新生成的缓存或中间产物 |

清理时先确认没有进程使用相应产物。运行磁盘可能保存用户写入的数据，不能仅因位于 `out/` 就当作无用文件删除；历史验收记录也应与 [启动验收](xv6-console.md)中的引用保持一致。临时诊断构建和缓存可清除，现用 `build/`、第三方参考源码和客户机预编译镜像应按用途保留。

## 文档分工

| 文档 | 阅读目的 |
| --- | --- |
| [README](../README.md) | 快速构建、运行与导航 |
| [xv6-plan.md](xv6-plan.md) | 阶段计划、当前进度与尚未验证范围 |
| [xlen-build.md](xlen-build.md) | RV32/RV64 构建与客户机位宽 |
| [sv39.md](sv39.md) | 分页、权限和流水线副作用约定 |
| [interrupts.md](interrupts.md) | 内核中断、时间、PLIC 与 UART 路由 |
| [interrupt-glossary.md](interrupt-glossary.md) | 中断缩写与寄存器名称速查 |
| [uart.md](uart.md) | 串口寄存器与宿主输入输出 |
| [virtio.md](virtio.md) | 块设备、磁盘后端、DMA 和错误处理 |
| [xv6-console.md](xv6-console.md) | 固定版本、补丁、启动方法和实际验收记录 |
| [tools/README.md](../tools/README.md) | 工具使用与产物格式 |

目录入口文档使用 `README.md`，专题文档使用小写英文与连字符命名。当前专题均放在 `docs/`，避免把参考源码、运行日志和设计说明混放。
