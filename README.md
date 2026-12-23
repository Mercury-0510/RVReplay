# RVReplay

RVReplay 是用 C 实现的 RISC-V 五级流水线模拟器，支持在浏览器中逐拍对照源码、汇编、流水线状态和 UART 输入输出。

**五级流水线逐拍回放**

![RVReplay 逐拍回放录屏预览](docs/pic/cpu-trace-preview.gif)

**Donut 源码与 UART 终端同步回放**

![Donut 回放演示：左侧源码跟随执行位置，UART 终端逐行绘制字符画，右侧显示流水线和寄存器](docs/pic/cpu-trace-preview-terminal.gif)

**底栏调用栈与特权级着色**

![RVReplay 底栏调用栈展示函数调用链，各帧按 U、S、M 特权级整框着色](docs/pic/cpu-trace-preview-stacks.gif)

[在线回放器](https://mercury-0510.github.io/RVReplay/) · [回放器说明](tools/README.md)

## 浏览器回放

打开 `tools/trace_view.html`，导入 `.rvt` 轨迹即可查看流水线、反汇编和逻辑调用栈。导入配套的 `.rvs` 源码包可定位源码行并在调用栈中显示函数名，导入 ELF 镜像可补全未执行的指令。

- **播放**　空格播放或暂停，`←` / `→` 单步，输入周期号后回车跳转。
- **调速**　用 `Ctrl+←` / `Ctrl+→` 切换 1、3、30、120、1000 拍/秒。
- **终端**　点击「终端显示」同步查看串口输出、光标和程序已读输入。浮窗可拖动、滚动，只读。
- **分析**　点选流水段查看指令和锁存值，结合 CPI 图、分支预测、控制状态和底栏调用栈分析执行过程。

## 快速开始

### 构建

需要 CMake 3.20+、GCC 或 Clang 和 zlib 开发库；准备 xv6 源码需要 Git，生成源码包需要 Python 3.6+ 和 GNU `addr2line`。以下命令在项目根目录执行。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DRISCV_XLEN=64 -DENABLE_TRACE=ON -DBUILD_TESTING=OFF
cmake --build build -j4
```

示例使用 RV64。运行 RV32 镜像时把 `RISCV_XLEN` 设为 `32`，并选用同宽度的 ELF；`ENABLE_TRACE=OFF` 的构建可省去 zlib 依赖。

### 运行预置程序

```bash
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf \
  --stop-pc test_done
```
```bash
./build/simulator programs/testcode/prebuilt/rv64/donut.elf \
  --max-cycles 400000000
```

第一条命令到达 `test_done` 时输出 `status=complete`；第二条在终端里播放 Donut UART 动画。

### 启动 xv6（不带轨迹）

首次运行先复制一份可写文件系统镜像，之后复用：

```bash
mkdir -p out/xv6/run
[ -f out/xv6/run/fs.img ] || cp programs/xv6/prebuilt/fs.img out/xv6/run/fs.img
```

xv6 需要 128 MiB 内存，启动时必须保留 `--ram-size 134217728`：

```bash
./build/simulator programs/xv6/prebuilt/kernel.elf \
  --disk out/xv6/run/fs.img --ram-size 134217728 --max-cycles 20000000000
```

看到 `$` 后可输入 Shell 命令。录制完整启动时在命令末尾加 `--trace out/traces/xv6.rvt`（先执行 `mkdir -p out/traces`），按 `Ctrl+C` 结束并等终端提示符返回，再导入轨迹。

### xv6 带轨迹运行与源码回放

下面录到 `main` 第一条指令退休，适合快速验证整条链路。

**1. 准备源码并生成源码包**

```bash
./programs/xv6/prepare-source.sh
python3 tools/source_map.py programs/xv6/prebuilt/kernel.elf \
  --source-root out/sources/xv6 \
  --alias 0x3ffffff000:0x80009000:0x1000 \
  -o out/sources/xv6.rvs
```

脚本会检出与预编译 ELF 配套的 xv6 版本并应用补丁，重复运行时复用已有源码。`--alias` 把 trampoline 的虚拟地址映射回内核 ELF，使 `uservec`、`userret` 能定位到 `kernel/trampoline.S`。生成结果应报告 `28/28` 个源码文件。补丁内容和用户态源码、`initcode` 的跟踪方法见 [xv6 说明](programs/xv6/README.md)。

**2. 录制同一 ELF**

```bash
mkdir -p out/traces
./build/simulator programs/xv6/prebuilt/kernel.elf \
  --disk out/xv6/run/fs.img --ram-size 134217728 --stop-pc main \
  --trace out/traces/xv6-main.rvt
```

应得到 `clock=113 retired=81 status=complete`。  
`--stop-pc main` 在入口指令于 WB 退休时停机。**可改用 `--max-cycles N` 来录制指定 N 个周期的 CPU 行为，达到上限状态为 `timeout`。**  
生成的 RVT 仍可导入回放器查看，也可用 `gzip -t` 检查压缩流。

**3. 在浏览器查看**

打开 `tools/trace_view.html` 或[在线回放器](https://mercury-0510.github.io/RVReplay/)，点「导入轨迹」选择 `out/traces/xv6-main.rvt`，再点「导入源码包」选择 `out/sources/xv6.rvs`。需要跟踪用户态时，先用 `./programs/xv6/prepare-user-sources.sh` 生成全部用户态源码包（含 `initcode.rvs`）。

底栏跳转到第 `113` 拍，源码视图保持「自动（默认 WB）」，应高亮 `kernel/main.c` 第 `12` 行。切到「汇编」，同一拍带 WB 标记的是 `0x800015b8`，点选流水段可查看地址、指令和锁存值。

![同一个 xv6 周期的汇编视图，左侧标出 IF 到 WB 的指令](docs/pic/trace_view_window.png)

### 只看汇编和周期

预编译的测试 ELF 可以直接录制，回放页只导入 RVT 即可：

```bash
mkdir -p out/traces
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf \
  --stop-pc test_smoke_done --trace out/traces/cpu-trace.rvt
```

[了解缩放、跟随和快捷键](tools/README.md)

## 回放自己的程序

按模拟器的 `RISCV_XLEN` 选择交叉编译参数，并加上 `-g` 保留 DWARF：

| 模拟器构建 | 交叉编译参数 |
| --- | --- |
| RV32（`RISCV_XLEN=32`） | `-march=rv32ima_zicsr -mabi=ilp32` |
| RV64（`RISCV_XLEN=64`） | `-march=rv64ima_zicsr -mabi=lp64` |

- **镜像**：小端 ELF，指令 4 字节对齐。当前 CPU 支持 IMA 和 CSR 指令，编译时避免生成压缩指令、硬件浮点、向量指令和 `fence.i`。
- **裸机程序**：需要启动入口、链接脚本和所需运行库；依赖操作系统的代码要适配目标环境，例如把终端输出改为 UART。自行提供这些组件时可用 `-ffreestanding -nostdlib`。
- **源码回放**：需要同一次构建的 ELF 和源码目录。可导入一个内核或裸机源码包，以及多个用户态源码包；带运行时重定位的程序可用 [`.rvsm` 映射文件](tools/README.md#用户态源码与映像映射)。

用同一份 ELF 生成源码包和轨迹：

```bash
elf=out/my-program.elf
sources=out/sources/my-program
mkdir -p out/sources out/traces
python3 tools/source_map.py "$elf" --source-root "$sources" -o out/sources/my-program.rvs
./build/simulator "$elf" --max-cycles 10000 --trace out/traces/my-program.rvt
```

`source_map.py` 会报告包含的源码文件数。DWARF 路径含构建机目录时可用 `--source-prefix` 去掉前缀；取指地址和链接地址有别名时用 `--alias RUNTIME:ELF_PC:SIZE` 配置。Donut 裸机示例（含重编命令）见 [tools/README.md](tools/README.md#donut-裸机示例)。

## 命令参考

### simulator 选项

运行方式为 `./build/simulator IMAGE [OPTIONS]`。镜像可以是位宽匹配的 ELF 或小端裸二进制。

| 选项 | 用途 |
| --- | --- |
| `--stop-pc 地址或符号` | 在指定指令退休后停止 |
| `--max-cycles N` | 周期上限，默认 `100000` |
| `--base ADDRESS` | 裸镜像装载地址，默认 `0x80000000`；ELF 使用自身地址 |
| `--ram-size BYTES` | 指定 RAM 字节数，最多 256 MiB |
| `--disk FILE` | 挂载文件系统或裸磁盘镜像，写入保存到该文件 |
| `--disk-readonly` | 以只读方式挂载 `--disk` 指定的镜像 |
| `--trace FILE` | 写入逐拍 RVT，需要构建时开启 `ENABLE_TRACE` |
| `--branch-predictor MODE` | `none`、`static`、`1bit` 或 `2bit`，默认 `2bit` |
| `--throttle CPS` | 限制每秒模拟周期数，默认 `0` 表示全速 |

### 命令行反汇编

```bash
python3 tools/disasm.py programs/testcode/prebuilt/rv64/riscv_tests.elf
python3 tools/disasm.py program.bin --xlen 32 --base 0x80000000
```

## 实现

模拟器用五级流水线运行 RV32IMA 或 RV64IMA，支持 M/S/U 特权级、陷阱、CSR、RV64 Sv39 分页，以及 UART、定时器、PLIC 和 VirtIO 磁盘。普通访存在 WB 完成实际读写，原子操作在 MEM 执行。`--trace` 每拍采集流水线状态、寄存器写回和架构事件，RVT2 分列编码后经 gzip 压缩；浏览器顺序读取、按需解码，读到首批周期即可播放。

`tools/source_map.py` 调用 GNU `addr2line` 生成 `.rvs` 源码包，回放时按 PC 查找区间并核对机器码。汇编列表按取指地址空间分组，Sv39 按页表根划分，S/U 共享页表根时归入同一组。格式与匹配规则见 [tools/README.md](tools/README.md)。

| 路径 | 作用 |
| --- | --- |
| `src/core/` | 流水线、分支预测、CSR 和 MMU |
| `src/system/` | 镜像装载、内存总线和外设 |
| `src/utils/` | RVT 采集、编码与异步写出 |
| `tools/lib/riscv_disasm.js` | 浏览器与命令行共用的指令表 |
| `tools/viewer/` | RVT 索引、源码回放、UART 终端和 CPI 图表 |

## 兼容性

- **平台**：面向 Linux（POSIX），未完整适配 Windows；除轨迹写出外的系统层（UART、VirtIO、信号等）仍依赖 POSIX。轨迹写在支持 C11 `<threads.h>` 的平台（如 glibc 2.28+）异步执行，Windows、macOS 等自动回退为单线程同步写出（未实测）。
- **编译**：CMake 3.20+，GCC 或 Clang，严格 C11（`-std=c11 -Wall -Wextra -Werror`）。RV32/RV64 均支持并通过测试；`ENABLE_TRACE=ON` 需要 zlib 开发库，`OFF` 不需要。
- **工具**：源码回放需要 Python 3.6+ 与支持 RISC-V 的 GNU `addr2line`；准备 xv6 源码需要 Git 和网络，打包 `initcode` 需要 RISC-V GCC 和 binutils；Node 测试需要 Node 18+；回放页需要支持 ES2020 的现代浏览器。
- **镜像**：小端 ELF（可含 DWARF）或裸二进制；主机端序已做非小端兜底（未实测）。

## 测试

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build --output-on-failure
node --test tests/test_rvt_viewer.cjs
```

CTest 覆盖模拟器、设备和命令行工具，Node 测试覆盖回放页的地址空间分组、特权级索引、源码包匹配、调用栈重建和 UART 终端回放。安装带提交日志的 Spike 后，可用 `python3 tools/spike_compare.py` 按退休指令、异常和中断逐条比对架构结果。

## 运行产物

`out/` 用于存放生成物：`sources/` 是源码检出与 RVS 源码包，`traces/` 是 RVT 轨迹（Spike 差分轨迹在 `spike/` 子目录），`xv6/run/` 是 xv6 可写镜像与运行记录，`spike/` 存放 Spike 日志与差分结果。

## HDL 协同仿真与结果回放

运行 `make -C hdl report` 可生成 [硬件验证](hdl/README.md) 的逐拍 CSV、汇总表与离线 HTML 图表。默认验证 RV32IMA 裸机子集，运行 `make -C hdl XLEN=64 report` 验证 RV64IMA 裸机子集，原有模拟器构建不依赖 Verilator。
