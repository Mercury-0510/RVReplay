# RVReplay

**用 C 实现的 RISC-V 五级流水线模拟器**，支持在浏览器逐拍回放。可以对照 C 或汇编源码、ELF 中的机器指令，以及指令经过 IF、ID、EX、MEM、WB 的各个周期。支持 RV32IMA、RV64IMA、M/S/U 特权级和 RV64 Sv39 分页。

![RVReplay 逐拍回放录屏预览](docs/pic/cpu-trace-preview.gif)

点击「加载 Donut 示例」可一键导入轨迹、镜像和源码包，跳到第 `158` 拍查看源码回放。 [在线回放器](https://mercury-0510.github.io/RVReplay/)

## 源码、汇编与周期如何连在一起

```mermaid
flowchart LR
    SRC["C / 汇编源码"] --> ELF["带 DWARF 的 RISC-V ELF"]
    SRC --> RVS[".rvs 源码包"]
    ELF --> RVS
    ELF --> RVT[".rvt 逐拍轨迹"]
    RVS --> VIEW["浏览器回放 · 源码 ↔ 汇编 ↔ 周期"]
    RVT --> VIEW
```

| 产物   | 从哪里来                                        | 在回放中的作用                                             |
| ------ | ----------------------------------------------- | ---------------------------------------------------------- |
| ELF    | 用 RISC-V 工具链构建，带 `-g` 时保留 DWARF      | 提供指令字、链接地址、符号和源码行号                       |
| `.rvs` | `tools/source_map.py` 读取 ELF 和同次构建的源码 | 将已核对的机器指令定位到文件、函数、行号和内联调用位置     |
| `.rvt` | `simulator --trace` 记录同一个 ELF 的执行       | 保存每拍的流水段、寄存器写回、控制状态、分支预测及异常事件 |
| `.rvsm` | 可选的运行时映像映射文件                       | 按地址空间、周期和加载地址选择用户源码包，支持 PIE 和共享库 |

打开同一份 ELF 对应的两个产物后，先找一个周期，再从该拍的流水段查看汇编和源码。只有 `.rvt` 时也可以回放流水线和反汇编。

![xv6 第 113 拍，源码窗高亮 kernel/main.c 第 12 行，WB 显示对应指令](docs/pic/source_replay.png)

图中第 `113` 拍，WB 退休 `0x800015b8` 处的 `addi x2, x2, -16`，源码窗高亮 `kernel/main.c` 第 `12` 行。截图使用同一内核的较长轨迹，图上方可看到后续 CPI。

## 快速开始

### 构建

需要 CMake 3.20+、GCC 或 Clang 和 zlib 开发库。准备 xv6 配套源码需要 Git，生成源码包需要 Python 3.6+ 和 GNU `addr2line`。以下命令在项目根目录执行。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DRISCV_XLEN=64 -DENABLE_TRACE=ON -DBUILD_TESTING=OFF
cmake --build build -j4
```

xv6 和 Donut 示例使用 RV64。要运行 RV32 镜像，将 `RISCV_XLEN` 设为 `32`，并使用相同位宽的 ELF。`ENABLE_TRACE=OFF` 的构建可省去 zlib 依赖。

### 运行自带测试

```bash
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf \
  --stop-pc test_done
```

看到 `status=complete` 表示程序到达 `test_done`。也可以直接运行 `programs/testcode/prebuilt/rv64/donut.elf`，在终端查看 Donut UART 动画。

```bash
./build/simulator programs/testcode/prebuilt/rv64/donut.elf \
  --max-cycles 400000000
```

### 启动 xv6 （不带轨迹）

首次运行时复制文件系统镜像，之后复用可写副本。启动和录制预置 xv6 都需要保留 `--ram-size 134217728`，以提供它使用的 128 MiB 内存。

```bash
mkdir -p out/xv6/run
if [ ! -e out/xv6/run/fs.img ]; then
  cp programs/xv6/prebuilt/fs.img out/xv6/run/fs.img
fi

./build/simulator programs/xv6/prebuilt/kernel.elf \
  --disk out/xv6/run/fs.img --ram-size 134217728 --max-cycles 20000000000
```

看到 `$` 后可输入 xv6 Shell 命令。若要录制完整启动，在这条命令末尾加上 `--trace out/traces/xv6.rvt`，并先创建 `out/traces/`。按 `Ctrl+C` 后等宿主终端提示符返回，再导入轨迹。

## 回放流水线

### xv6 带轨迹运行与源码回放

这个示例在 `main` 的第一条指令退休时停止，适合快速验证整条链路。

**1. 准备配套源码并生成源码包**

```bash
./programs/xv6/prepare-source.sh
python3 tools/source_map.py programs/xv6/prebuilt/kernel.elf \
  --source-root out/sources/xv6 \
  --alias 0x3ffffff000:0x80009000:0x1000 \
  -o out/sources/xv6.rvs
```

脚本检出与预编译 ELF 配套的 xv6 版本并应用补丁，重复运行时复用已准备好的源码。生成结果应报告 `28/28` 个源码文件。`--alias` 将 trampoline 的虚拟地址映射回内核 ELF，使 `uservec` 和 `userret` 能定位到 `kernel/trampoline.S`。已有轨迹可以重新导入生成的源码包。 [补丁说明](programs/xv6/README.md)

**2. 挂载文件系统并录制同一个 ELF**

```bash
mkdir -p out/traces out/xv6/run
if [ ! -e out/xv6/run/fs.img ]; then
  cp programs/xv6/prebuilt/fs.img out/xv6/run/fs.img
fi

./build/simulator programs/xv6/prebuilt/kernel.elf \
  --disk out/xv6/run/fs.img --ram-size 134217728 --stop-pc main \
  --trace out/traces/xv6-main.rvt
```

应得到 `clock=113 retired=81 status=complete`。`--stop-pc main` 在 `main` 的入口指令于 WB 退休时停机。要按周期上限录制，可改用 `--max-cycles N`。达到上限时状态为 `timeout`，关闭后的 RVT 仍可导入，也可用 `gzip -t` 检查压缩流。

**3. 在浏览器对照源码、汇编和周期**

1. 用 Chrome 或 Edge 打开本地 `tools/trace_view.html`，或进入[在线回放器](https://mercury-0510.github.io/RVReplay/)。
2. 点「导入轨迹」，选择 `out/traces/xv6-main.rvt`，再点「导入源码包」，选择 `out/sources/xv6.rvs`。
3. 在底栏跳转至第 `113` 拍。源码视图选择「自动（默认 WB）」，应看到 `kernel/main.c` 第 `12` 行高亮。
4. 切到「汇编」，在同一拍找到带 WB 标记的 `0x800015b8`。点选流水段可查看它的地址、指令和锁存值。

![同一个 xv6 周期的汇编视图，左侧标出 IF 到 WB 的指令](docs/pic/trace_view_window.png)

汇编视图保留同一拍的流水段标记。默认定位到 IF，点选某个流水段后可跟随该段。源码视图默认跟随 WB，也可以固定流水段。所选流水段空闲时，上次高亮会淡化并标记为「上次定位」。编译器提供内联位置时，下拉框可在函数体和调用处之间切换。

#### 跟踪 xv6 用户态源码

先录制一条进入用户态的轨迹，例如按[启动 xv6](#启动-xv6-不带轨迹)的说明录制到 Shell 启动后，再执行 `ls`。`--stop-pc main` 的示例只录制到内核入口。用录制时挂载的磁盘镜像和已准备好的配套源码生成用户程序的源码包。

```bash
python3 tools/xv6_source_map.py out/xv6/run/fs.img \
  --source-root out/sources/xv6 -o out/sources/xv6-user
```

导入轨迹后，点「导入用户态源码」，一次选中输出目录中的全部 `.rvs`。重新导入会替换之前选中的用户源码包。点「导入源码包」加载 `xv6.rvs`，即可随流水段在内核与用户源码之间切换。

不同进程可以使用相同的虚拟 PC。轨迹读完后，回放器会比较每段连续 U 态执行中的 PC 和机器码，只有至少观察到两个不同 PC 且只剩一个匹配的 ELF 时，才查该源码包的行号。证据不足时仍可查看汇编。[映像映射格式](tools/README.md#用户态源码与映像映射)

如果源码目录缺少 `user/usys.S`，打包脚本会在临时目录用 Perl 生成它。

首次进入 U 态时执行的是内核内嵌的 `initcode`。它的原始源码在 `user/initcode.S`。如需跟踪这一段，用 RISC-V GCC 和 binutils 构建 `user/initcode.out`，将生成的源码包与磁盘中的用户程序包一起导入。

```bash
make -C out/sources/xv6 TOOLPREFIX=riscv64-unknown-elf- user/initcode
python3 tools/source_map.py out/sources/xv6/user/initcode.out \
  --source-root out/sources/xv6 -o out/sources/xv6-user/initcode.rvs
```

### 只看汇编和周期

测试程序的 ELF 可以直接录制。回放页只需导入 RVT，「导入镜像」可补充轨迹中尚未执行的指令。

```bash
mkdir -p out/traces
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf \
  --stop-pc test_smoke_done --trace out/traces/cpu-trace.rvt
```

| 面板           | 可以查看                                                                 |
| -------------- | ------------------------------------------------------------------------ |
| 流水线与寄存器 | 各级指令、前进与停顿、冲刷、异常和整数寄存器写回                         |
| 汇编           | 当前指令和所属地址空间，可固定一个页表根或对比全部                       |
| CPI            | 滑动窗口内的周期数除以退休指令数。曲线、填充和滑条的切换标记按特权级着色，U 绿、S 蓝、M 橙 |
| 控制状态       | 特权级、CSR 变化、Sv39 页表根、中断和 LR/SC 保留状态                     |
| 分支预测       | 退休分支命中率、预测与实际次址，以及动态预测器的计数器和预测表           |

底栏可逐拍前后查看、输入周期跳转或调整播放速率。将鼠标放在 CPI 曲线上滚动，可围绕指针缩放。按住 Shift 可微调，按 `+` 或 `-` 可围绕当前拍缩放。图下滑条显示整条轨迹的特权态切换，可拖动选区边缘缩放或双击恢复全览。窄窗口通过面板标签切换。

## 回放自己的程序

按模拟器的 `RISCV_XLEN` 选择交叉编译参数，再加上 `-g` 生成 DWARF 调试信息。

| 模拟器构建              | 交叉编译参数                       |
| ----------------------- | ---------------------------------- |
| RV32（`RISCV_XLEN=32`） | `-march=rv32ima_zicsr -mabi=ilp32` |
| RV64（`RISCV_XLEN=64`） | `-march=rv64ima_zicsr -mabi=lp64`  |

- **指令与镜像**使用小端可执行 ELF，指令按 4 字节对齐。当前 CPU 支持 IMA 和 CSR 指令，编译时避免生成压缩指令、硬件浮点、向量指令或 `fence.i`。
- **裸机源码**需要启动入口、链接脚本和程序所需的运行库。依赖操作系统服务的代码要适配目标环境，例如把终端输出改成 UART。自行提供这些组件的裸机工程可使用 `-ffreestanding -nostdlib`。
- **源码回放**使用同次构建的 ELF 和源码目录，保留 DWARF。可导入一个内核或裸机源码包及多个用户态源码包。带运行时重定位的用户程序可导入 [`.rvsm` 映射文件](tools/README.md#用户态源码与映像映射)。

用同一份 ELF 生成源码包和轨迹。将 `elf` 和 `sources` 换成自己的路径。按 ELF 链接地址取指的程序可省略 `--alias`。

```bash
elf=out/my-program.elf
sources=out/sources/my-program
mkdir -p out/sources out/traces
python3 tools/source_map.py "$elf" --source-root "$sources" -o out/sources/my-program.rvs
./build/simulator "$elf" --max-cycles 10000 --trace out/traces/my-program.rvt
```

`source_map.py` 会报告包含的源码文件数。DWARF 路径使用了构建机目录时，可用 `--source-prefix` 去掉该前缀。程序的取指地址和链接地址有明确别名时，可用 `--alias RUNTIME:ELF_PC:SIZE` 配置。将两个产物依次导入回放器即可查看。

<details>
<summary>示例：给裸机 Donut 加上源码回放</summary>

Donut 的原始定点算法可从作者的代码页获取。 [Andy Sloane 的定点 C 源码](https://www.a1k0n.net/2021/01/13/optimizing-donut.html#getting-rid-of-float-too) · [作者的 GitHub Gist](https://gist.github.com/a1k0n/80f48aa8911fffd805316b8ba8f48e83)

仓库提供 RV64 UART 移植源码和带 DWARF 行号的预编译 ELF。可以直接用这两项生成源码包和轨迹。 [移植源码](programs/testcode/donut/) · [Donut ELF](programs/testcode/prebuilt/rv64/donut.elf)

```bash
mkdir -p out/sources out/traces
python3 tools/source_map.py programs/testcode/prebuilt/rv64/donut.elf \
  --source-root programs/testcode/donut -o out/sources/donut.rvs
./build/simulator programs/testcode/prebuilt/rv64/donut.elf \
  --stop-pc donut_main --trace out/traces/donut.rvt
```

导入轨迹和源码包后跳到第 `158` 拍，源码视图会高亮 `donut-rv64.c` 第 `15` 行。要观察动画循环内部，可改用周期上限录制更长的轨迹。

修改移植源码后，可以用以下命令重编。构建输入包括 `donut-rv64.c`、`uart_runtime.c`、`uart_runtime.h`、`start.S` 和 `link.ld`。重新生成源码包和轨迹时使用编译输出的 `out/donut/donut-debug.elf`。

```bash
mkdir -p out/donut
riscv64-unknown-elf-gcc -std=c11 -Os -g -ffreestanding -fno-builtin -fno-pie \
  -march=rv64ima_zicsr -mabi=lp64 -mcmodel=medany -msmall-data-limit=0 \
  -nostdlib -nostartfiles -Wl,--no-relax -T programs/testcode/donut/link.ld \
  programs/testcode/donut/start.S programs/testcode/donut/donut-rv64.c \
  programs/testcode/donut/uart_runtime.c \
  -o out/donut/donut-debug.elf
```

</details>

## 实现

### 取指地址、机器码和源码行

`tools/source_map.py` 离线调用 GNU `addr2line`，将相邻且源码位置相同的地址合并成区间。源码包保留 ELF 位宽、指纹、用于校验的指令字和可按文件读取的源码正文。回放器按所选流水段的 PC 查区间，核对实际机器码后高亮源码行。虚拟地址别名先换算为 ELF 链接地址。

汇编列表根据取指时的有效地址空间和指令字去重。直接寻址单独成组，Sv39 按页表根分组。同一个 Sv39 页表根下的 S 和 U 指令共享一组，取指特权级可在流水段详情中查看。切换页表时，仍在流水线里的指令保留原来的取指归属。

用户态源码按取指地址空间和周期选择映像。`.rvsm` 可提供 ELF 标识、运行地址和链接地址。固定地址用户程序也可通过已有 RVT 的多条取指记录匹配，每段连续用户态执行独立判定。匹配在回放器读完轨迹后按需运行，模拟器和 RVT 写入保持原样。

### 从模拟器到时间轴

模拟器用五级流水线运行 RV32IMA 或 RV64IMA，支持陷阱、CSR、Sv39 分页及 UART、定时器、PLIC 和 VirtIO 磁盘。普通访存在 WB 完成实际读写，原子操作在 MEM 执行。`--trace` 在每拍采集阶段锁存值、状态及架构事件。

RVT2 按块分列编码并经 gzip 压缩。浏览器顺序读取，首批周期就绪即可播放。已读分段压缩缓存，跳转时按需解码。源码文件也在显示时读取，CPI 概览按分段采样生成。

| 路径                         | 作用                          |
| ---------------------------- | ----------------------------- |
| `src/riscvsim/core/`         | 流水线、分支预测、CSR 和 MMU  |
| `src/riscvsim/system/`       | 镜像装载、内存总线和外设      |
| `src/riscvsim/utils/trace.c` | RVT 采集与编码                |
| `tools/lib/riscv_disasm.js`  | 浏览器与命令行共用的指令表    |
| `tools/viewer/`              | RVT 索引、源码回放和 CPI 图表 |

## 命令参考

### simulator 选项

运行方式为 `./build/simulator IMAGE [OPTIONS]`。镜像可以是位宽匹配的 ELF 或小端裸二进制。

| 选项                      | 用途                                                 |
| ------------------------- | ---------------------------------------------------- |
| `--stop-pc 地址或符号`    | 在指定指令退休后停止                                 |
| `--max-cycles N`          | 周期上限，默认 `100000`                              |
| `--base ADDRESS`          | 裸镜像装载地址，默认 `0x80000000`。ELF 使用自身地址  |
| `--ram-size BYTES`        | 指定 RAM 字节数，最多 256 MiB                        |
| `--disk FILE`             | 挂载文件系统或裸磁盘镜像，写入保存到该文件           |
| `--disk-readonly`         | 以只读方式挂载 `--disk` 指定的镜像                   |
| `--trace FILE`            | 写入逐拍 RVT，需要构建时开启 `ENABLE_TRACE`          |
| `--branch-predictor MODE` | 选择 `none`、`static`、`1bit` 或 `2bit`，默认 `2bit` |
| `--throttle CPS`          | 限制每秒模拟周期数，默认 `0` 表示全速                |

### 命令行反汇编

命令行反汇编可以单独查看 ELF 或裸镜像里的地址、机器码和助记符。

```bash
python3 tools/disasm.py programs/testcode/prebuilt/rv64/riscv_tests.elf
python3 tools/disasm.py program.bin --xlen 32 --base 0x80000000
```

## 测试

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build --output-on-failure
node --test tests/test_rvt_viewer.cjs
```

CTest 覆盖模拟器、设备和命令行工具。Node 测试覆盖浏览器的地址空间分组、特权级索引和源码包匹配。使用带提交日志的 Spike 时，还可按退休指令、异常和中断逐条比对架构结果。

```bash
python3 tools/spike_compare.py
```

## 运行产物

| 目录           | 内容                                           |
| -------------- | ---------------------------------------------- |
| `out/sources/` | 源码检出与 RVS 源码包                          |
| `out/traces/`  | RVT 轨迹，Spike 差分的轨迹位于 `spike/` 子目录 |
| `out/xv6/run/` | xv6 可写磁盘镜像与运行记录                     |
| `out/spike/`   | Spike 日志与差分结果                           |
