# riscv-sim

用 C 编写的、可选择 RV32IMA/RV64IMA 的五级流水模拟器，用于学习指令执行、流水线时序和处理器验证。提供命令行运行、CPU 数据通路回放和 Spike 差分工具。

## 当前状态

- 单核、单发射、顺序执行，支持数据相关停顿和分支冲刷。
- 实现 RV32I/RV64I、乘除法、原子指令及 CSR 访问。已支持 M/S/U 模式切换、S 模式 CSR 与别名、异常与中断委托、按特权级区分 `ECALL` 原因、`MRET`/`SRET`、PMP（TOR/NA4/NAPOT）和 `WFI`；特权功能的后续工作见 [xv6 支持计划](docs/xv6-plan.md)。
- 支持匹配所选位宽的小端 ELF32（ILP32）或 ELF64（LP64）与原始二进制装载、提交/异常/中断轨迹和定向测试。Spike 差分包含整数指令、CSR、原子操作、异常、M/S/U 切换及可控机器定时中断六组通用用例，RV64 另有 Sv39 用例。
- RV64 支持 [Sv39 分页](docs/sv39.md)：三级页表、4 KiB/2 MiB/1 GiB 页、权限检查、缺页异常、硬件 A/D 更新和 `SFENCE.VMA`，覆盖取指、普通访存与原子操作。RV32 保留 Bare。

目前支持 RV32/RV64 程序验证、机器定时中断、MTIP 转发 SSIP、单 hart PLIC 和 16550 UART 中断；`time` CSR 与设备 `mtime` 一致。已实现 VirtIO MMIO 块设备与磁盘镜像后端，固定 xv6 可启动 `init` 和 shell，执行 `echo`、`ls`、`cat` 及文件写入读回。支持范围和验证记录见 [xv6 启动验收](docs/xv6-console.md)。原子操作在 RV32 下支持 `.W`，RV64 下还支持 `.D`，使用转换后的物理 RAM 地址执行。

## 快速开始

需要 CMake 3.20+、支持 C11 和 `__int128` 的 GCC/Clang 编译器；宿主终端使用 POSIX 接口（如 Linux）。启用轨迹采集需要 zlib 开发库，启用测试需要 Python 3。Python 工具仅使用标准库。运行仓库中的预编译示例不需要 RISC-V 交叉工具链或 Spike；重编客户机镜像需要交叉工具链，Spike 差分验证需要另行安装 Spike。

以下命令在项目根目录执行。

### 构建

日常运行使用 `Release`。需要用调试器单步查看模拟器的 C 代码时，将 `CMAKE_BUILD_TYPE` 改为 `Debug`。

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DRISCV_XLEN=64 \
  -DENABLE_TRACE=ON
cmake --build build -j4
```

`-S .` 指定源码目录，`-B build` 指定构建目录，`-j4` 使用 4 个并行编译任务。

| 可选参数           | 默认值 | 说明                                                                   |
| ------------------ | ------ | ---------------------------------------------------------------------- |
| `CMAKE_BUILD_TYPE` | 未指定 | `Release` 开启优化，适合日常运行和启动 xv6。`Debug` 便于单步调试。   |
| `RISCV_XLEN`       | `64`   | 客户机位宽，可选 `32` 或 `64`；不改变宿主机编译器位宽                  |
| `ENABLE_TRACE`     | `ON`   | 编译 `--trace` 采集功能并链接 zlib                                    |
| `BUILD_TESTING`    | `OFF`  | 启用后编译测试程序、注册 CTest 用例，并需要 Python 3                  |

日常可复用同一个构建目录；需要同时保留不同配置时，再修改 `-B` 目录名，并让后续构建、运行和测试命令使用同一目录。

表中默认值适用于首次配置；已有目录中省略某个 `-D` 参数会沿用缓存值，修改配置时应显式传入新值。

### 运行与测试

仓库提交了预编译的 `programs/testcode/prebuilt/rv64/diff_smoke.elf`，无需交叉工具链：

```bash
./build/sim programs/testcode/prebuilt/rv64/diff_smoke.elf --stop-pc test_done
```

RV32 构建使用 `prebuilt/rv32/` 下的镜像。重编示例可执行 `make -B -C programs/testcode XLEN=32` 或 `XLEN=64`，输出到对应的预编译目录。

正常结束时统计信息包含 `retired=33 status=complete`。`--stop-pc` 接受符号名或数字地址；`test_done` 之后是外部环境的退出序列和等待循环，因此示例在该标签处的指令退休后停止。镜像源码见 [programs/testcode/diff_smoke.S](programs/testcode/diff_smoke.S)，改动后按所选 `XLEN` 重建并一并提交镜像。

运行回归测试时，显式开启 `BUILD_TESTING`。

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

### 查看流水轨迹

[在 GitHub Pages 打开回放页](https://mercury-0510.github.io/riscv-sim/)

普通运行省略 `--trace`。需要观察 CPU 时，用默认的 RV64、`ENABLE_TRACE=ON` 构建，并采集一份 RVT 无损压缩逐拍轨迹。

```bash
mkdir -p out
./build/sim programs/testcode/prebuilt/rv64/diff_smoke.elf \
  --stop-pc test_done --trace out/cpu-trace.rvt
```

在浏览器打开 `tools/trace_view.html`，选取 `out/cpu-trace.rvt`。可选取原始 ELF 或裸镜像，查看包含未执行指令的反汇编。RV32 构建使用 `prebuilt/rv32/` 下的对应镜像。 [轨迹工具](tools/README.md#cpu-数据通路回放) · [RVT 文件格式](docs/trace-format.md)

运行扩展 Spike 差分（需安装启用提交日志的 Spike）：

```bash
python3 tools/spike_compare.py --sim build/sim --suite
```

脚本自动匹配模拟器位宽；覆盖范围和中断触发方式见 [轨迹工具](tools/README.md#提交结果差分spike)。

镜像位宽必须匹配模拟器：RV32 使用 ELF32/ILP32，RV64 使用 ELF64/LP64。裸镜像用 `--base` 指定装载地址；不支持压缩或浮点指令。裸镜像到末尾后排空流水线，ELF 运行由 `--stop-pc`、异常或周期上限结束，允许执行初始代码区以外的 RAM 代码。`--throttle N` 将目标速度限制为每秒 N 个模拟周期（省略或 0 表示全速），便于串口交互；等待输入时也消耗模拟周期，可配合调大 `--max-cycles`。完整参数可通过 `./build/sim --help` 查看。

### 运行 xv6 shell

仓库提供预编译的 `programs/xv6/prebuilt/kernel.elf` 和 `fs.img`。用 RV64 Release 构建模拟器后，可以直接启动 xv6。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRISCV_XLEN=64 -DENABLE_TRACE=OFF
cmake --build build -j4
./xv6-run.sh
```

脚本每次在 `out/xv6-run/session.*` 创建可写磁盘副本，并打印路径。等待 `$` 后输入命令，按 Ctrl-C 退出。要重编内核或用 QEMU 对照，见 [xv6 构建与启动说明](docs/xv6-console.md)。

## 项目结构

```text
src/riscvsim/
    main.c           主流程、镜像装载、结果输出与资源清理
    cli.c/.h         命令行解析与配置检查
    core/            CPU 状态、五级流水、指令执行、CSR 与 MMU
    system/          机器接线、RAM/MMIO、镜像装载、UART、定时器、PLIC 与 VirtIO
    utils/           逐拍轨迹
programs/            被模拟机器的程序
    testcode/        汇编测试程序、链接脚本与 Makefile
        prebuilt/    预编译 ELF，按 rv32/rv64 分类
    xv6/             固定 xv6 版本的补丁、预编译内核与文件系统镜像
tests/              C 测试：指令、流水时序、装载与命令行契约；工具测试为 Python
tools/              CPU 回放、反汇编与 Spike 差分
docs/               功能设计说明
CMakeLists.txt       构建与测试入口
```

`core/` 通过 `SimBus` 访问系统内存，不依赖具体后端。核心编为 `riscv_core` 静态库，内存模块编为 `sim_memory`；`sim_machine` 负责连接 CPU 和设备，并按模拟周期推进时间。阅读代码可从 [main.c](src/riscvsim/main.c)、[machine.c](src/riscvsim/system/machine.c) 和 [core.c](src/riscvsim/core/core.c) 开始。

各文件的职责、两个 `memory.c` 的区别、客户机程序与产物清理规则见 [项目目录与代码导读](docs/project-structure.md)。本地 `marss-riscv/` 是可选参考源码，不参与当前构建。

`build/` 保存当前配置的编译产物，运行与验证产物集中在 `out/`；两者均不纳入版本控制：

```text
out/
    spike/           Spike 差分结果，按 rv32/rv64 和程序名分层
    xv6/             固定版本的 xv6 参考源码与客户机镜像
    xv6-logs/        xv6 控制台、模拟器结果和 QEMU 验收日志
    xv6-run/         xv6 运行磁盘副本、shell 验收日志与结果
```

示例轨迹按需生成到 `out/`。Python 缓存和过期验证日志可直接删除；仓库中的 `programs/testcode/prebuilt/` 是随源码维护的客户机镜像。

## 文档

- [项目目录与代码导读](docs/project-structure.md)：目录职责、运行关系、代码入口和清理规则。
- [xv6 支持计划](docs/xv6-plan.md)：剩余功能、实施顺序与验收条件。
- [RV32/RV64 构建选项](docs/xlen-build.md)：位宽选择、实现约定与镜像构建。
- [UART 设备](docs/uart.md)：寄存器、宿主交互与程序行为。
- [Sv39 分页与访存快路径](docs/sv39.md)：页表与权限、TLB、物理 RAM 快路径和验证方法。
- [内核中断](docs/interrupts.md)：中断路由、统一时间、PLIC、UART 中断与最小调度验收。
- [中断缩写与术语](docs/interrupt-glossary.md)：特权模式、中断位、CSR、PLIC 和 UART 名称速查。
- [VirtIO 块设备](docs/virtio.md)：磁盘后端、队列、DMA、错误处理与 shell 验收。
- [xv6 启动控制台验收](docs/xv6-console.md)：固定版本、构建与启动复现。
- [xv6 冷启动优化方案](docs/xv6-boot-optimization.md)：缩小 `PHYSTOP` 和对齐宽写的实施与验收步骤。
- [xv6 指令清单](docs/xv6-commands.md)：常用 shell 命令、用法和测试程序。
- [轨迹工具](tools/README.md)介绍浏览器回放和 Spike 差分。

第 6 步代码和基础 shell 验收已有记录；`usertests copyin` 长测曾超时，完整测试集尚未验证，`mkdir` 后执行 `ls` 无输出的运行反馈也仍待定位。具体结果与停止状态见 [启动验收](docs/xv6-console.md#验收与日志)。

## 测试结构

测试合并为八组，使用 `ctest --test-dir build --output-on-failure` 一次运行：

| 文件                      | 覆盖范围                                                   |
| ------------------------- | ---------------------------------------------------------- |
| `tests/test_core.c`       | RV32/RV64IMA 指令、流水线停顿/冲刷、CSR、异常与返回        |
| `tests/test_devices.c`    | RAM/MMIO、UART、定时器                                     |
| `tests/test_system.c`     | 高地址总线访存、原子保留、中断和机器运行                   |
| `tests/test_image.c`      | ELF32/ELF64 解析、段装载、符号和畸形镜像                   |
| `tests/test_mmu.c`        | Sv39 页表、权限、A/D、缺页异常、围栏、虚拟 MMIO 与原子别名 |
| `tests/test_interrupts.c` | PLIC、UART 中断、委托/屏蔽/返回、统一时间和精确中断边界    |
| `tests/test_virtio.c`     | 块设备协商、队列、DMA、磁盘持久化、中断与错误路径          |
| `tests/test_tools.py`     | 命令行、逐拍轨迹、回放、反汇编和 Spike 工具                |

`test_util.h` 共用断言和指令编码器。关闭轨迹时跳过依赖 `--trace` 的用例。

## 开发

提交前在本地运行上述构建和回归测试。

目录入口文档使用 `README.md`；`docs/` 中的专题文档使用小写英文名称，多个单词以连字符分隔，采用“主题”或“主题-用途”命名，例如 `uart.md`、`xv6-plan.md`。

安装 `clang-format` 后重新运行 CMake 配置，即可使用 `cmake --build build --target fmt` 格式化项目的 C 源码和头文件。格式规则见 `.clang-format`。
