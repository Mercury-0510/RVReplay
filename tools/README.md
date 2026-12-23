# 回放、反汇编与差分工具

工具入口是 `trace_view.html`、`disasm.py` 和 `spike_compare.py`。`viewer/` 放回放脚本、样式和浏览器依赖，`lib/` 放共用反汇编与 Python RVT 读取模块。

Python 脚本使用标准库，差分工具另需 Spike 可执行文件。回放和差分示例使用开启 `ENABLE_TRACE` 的 RV64 模拟器。 [构建说明](../README.md#构建)

## CPU 数据通路回放

`--trace FILE` 把每拍的流水线状态、控制寄存器和架构事件写入 RVT 无损压缩文件。采集端对字段分列，使用差分变长整数编码，再对数据流做 gzip 压缩。

```bash
mkdir -p out/traces
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf \
  --stop-pc test_smoke_done --trace out/traces/cpu-trace.rvt
```

在浏览器直接打开 `tools/trace_view.html`，点击「导入轨迹」选择 `out/traces/cpu-trace.rvt`。使用支持 `CompressionStream` 和 `DecompressionStream` 的浏览器即可离线回放。回放页固定在一个视口内，汇编、寄存器等可在各自面板内滚动。窄屏或矮窗口用标签切换面板。导入轨迹时顶栏显示加载进度，读取与索引期间会更新进度条。底栏输入已读取的周期号，回车或点击「跳转」可暂停并定位。速率可直接选择每秒 1、3、30、120 或 1000 拍，也可按 Ctrl+← 或 Ctrl+→ 降低或提高一档。鼠标点击控件后，空格仍用于播放或暂停，左右方向键用于逐拍查看。通过 Tab 选中控件后可用键盘操作该控件，输入框编辑也保留原有按键。

汇编窗口按取指时的有效地址空间分组，并标记本拍各流水段的指令。直访物理地址的指令归入「直接寻址」，启用 Sv39 的指令以页表根命名。S 和 U 模式共享同一页表根时使用同一个组，实际取指特权级可在流水段详情中查看。同一页表根复用时仍会归入同一组。

默认跟随选中的流水段，未选中时跟随 IF。IF 空闲时使用本拍仍在流水线里的指令。切换页表当拍的 WB 和冲刷指令归属旧页表。可以固定分组或选「全部」对比同址指令。关闭「自动定位」后，播放时可以自行滚动查看。

「导入镜像」可补全 ELF 可执行段或裸镜像的反汇编。裸镜像的首地址取自轨迹的首拍 PC。回放器用轨迹中的 PC 和机器码匹配镜像；归属不明确的指令可在「导入镜像」和「全部」中查看。寄存器、锁存值和写回值按 RV32 或 RV64 位宽切换为十六进制、有符号十进制或无符号十进制。地址和机器码采用十六进制。

每条记录描述一个周期。IF 显示本拍取指，ID、EX、MEM、WB 显示在该拍处理或保留的指令，阶段箭头显示时钟边沿的实际传递。结构图里的 PC 是本拍开始的待取指地址，点选 IF 可对照下一拍的 PC。寄存器堆显示该拍写回后的值。普通 load/store 在 WB 执行实际存取，原子操作在 MEM 执行。

导入轨迹时默认不选中流水段。点击流水段打开详情弹窗，字段可分列浏览。点击弹窗外部、点击「关闭」或按 Esc 均可返回。

流水段和汇编标记用绿色表示前进或退休，珊瑚红表示空闲，琥珀色表示停顿，蓝色表示保留，紫色表示冲刷，深红表示陷阱。蓝色描边标出所选流水段，绿色高亮标出本拍写回的整数寄存器。流水线下方显示本拍停顿或冲刷的原因。

CPI 曲线显示滑动窗口的「周期数 ÷ 退休指令数」。按轨迹总周期数选择窗口，例如 10 万拍选 100 拍，100 万拍选 1000 拍。可在图上方手动修改，点击「自动」恢复按长度选择。窗口为 N 拍时，横轴从第 N+1 拍开始，使用相隔 N 拍的两条记录计算退休数差值。曲线、浅色填充和图底色带按拍末特权级着色，U 为绿、S 为蓝、M 为橙，黑色分隔线标出模式切换；全局概览下也会按像素汇总显示切换分隔线，同一像素内的多次切换仍可见于下方滑条；可用「分割线」按钮显示或隐藏这些分割线。长轨迹的概览使用分段采样，放大后可查看逐拍曲线。当前拍的读数保留两位小数，窗口内没有指令退休时显示为「—」。

在 CPI 绘图区向上滚动可围绕鼠标指向的周期放大，向下滚动可缩小，按住 Shift 滚动可进一步微调。按 `+`（或 `=`）和 `-` 可围绕当前拍缩放。

图下滑条覆盖整条轨迹。绿、蓝、橙短竖线从上到下按 U、S、M 三排显示切换后的特权级，落在同一像素的切换可以在各自的排上同时可见。带三角标记的蓝色竖线标出当前拍。选区宽度与可见周期范围成比例，最窄为 6 像素。拖动选区边缘可缩放，拖动中段或图面可平移，双击滑条恢复全览。按住 Shift 再拖动可细调，也可以用 Tab 聚焦边缘后按方向键微调。勾选「跟随当前拍」后，当前拍移出视窗时会自动平移。CPI 窗口未满时，图面游标停在左侧。悬停可查看对应拍的 CPI 和特权级，点击图中可跳转。图表高度随窗口布局设定，纵轴随可见 CPI 范围调整刻度。

控制面板显示当前特权级、设备时间和 LR/SC 保留状态。仅当前特权级使用浅色高亮，U、S、M 分别对应浅绿、浅蓝、浅橙。中断矩阵用指示灯区分硬件线、待处理位和使能位。CSR 面板在有变化时高亮，顶部列出本拍全部变化的寄存器。收起「全部 CSR」后仍可跟踪变化。点击寄存器名可暂停并定位到这一行。悬停在寄存器、位域和中断缩写上可查看全称。RV64 还显示 `satp` 的 Sv39 根页表地址和 TLB 世代。

RVT2 保存采集时选用的分支预测策略，`simulator` 默认使用 `2bit`。使用 `1bit` 或 `2bit` 时，状态机显示最近在 WB 退休的分支所用的表项和值。分支退休当拍，按计数器更新前后的值高亮对应箭头，实际跳转用绿、不跳用红。计数器饱和时高亮自环。点击「预测表」可打开 256 格染色表，查看当前周期结束后各项的值。绿、红分别表示预测跳转、不跳，两位计数器的强状态颜色更深。蓝框标出状态机正在显示的那一格。回放从 WB 退休记录还原预测表。命中率按已退休的条件分支计算。点击流水段可查看取指时读到的计数器、预测地址、实际地址或退休时的更新。

底栏调用栈按已退休的调用/返回指令重建当前逻辑调用链，以陷阱入口和 `mret`/`sret` 为帧边界，最右侧高亮当前帧。每帧按 U、S、M 整框着色；导入 `.rvs` 后显示函数名、文件和行号，悬停可查看指令地址、进入方式和内联调用链。调用栈由控制流推导，不读取栈内存，`swtch` 等上下文切换或尾调用只反映当前控制流可确定的部分。

RVT1 和 RVT2 都使用一条连续的 gzip 流。回放页从文件开头顺序解压，首批周期就绪后即可播放，时间轴会随读取进度扩展。已读的数据按小段缓存，跳转时按需读取对应段；页面优先异步写入浏览器的本地 IndexedDB 缓存，浏览器限制存储时退回内存缓存，避免在索引阶段二次压缩和解压。完整 CPI 概览在轨迹读完后生成。

运行 `node --test tests/test_rvt_viewer.cjs` 可检查同址指令分组、跨块页表切换、源码别名、机器码核对和逻辑调用栈重建。

## 源码回放

带 DWARF 的 ELF 可以和同次构建的源码生成本地 `.rvs` 包。示例生成的源码包存放在 `out/sources/`。`source_map.py` 使用 GNU `addr2line` 一次提取地址区间，浏览器按需读取包内的源文件。 [xv6 从构建到回放的步骤](../README.md#xv6-带轨迹运行与源码回放)

在回放页导入 RVT，再点「导入源码包」加载内核或裸机 ELF 的源码包。源码视图默认跟随 WB 当拍退休的指令，可以点选流水段、用下拉框固定流水段，或在多个内联位置间切换。所选流水段空闲时，上次高亮会淡化并标记为「上次定位」。回放器会核对轨迹机器码和包内 ELF 的对应指令。

`--alias RUNTIME:ELF_PC:SIZE` 可显式配置虚拟地址别名。`--source-prefix` 可移除 DWARF 中的构建目录前缀。只导入地址和行号时可以省略 `--source-root`。需要指定交叉工具链时用 `--addr2line`。

### 用户态源码与映像映射

对固定地址用户程序，为录制环境中的候选 ELF 用 `source_map.py` 生成 `.rvs`，再用「导入用户态源码」一起选中。自动匹配只在导入时运行，复用 RVT 分页缓存，并跳过没有用户态执行的块；每段连续 U 模式执行至少观察到两个不同 PC，且全部指令字只支持一个候选时才定位源码，否则回退查看汇编。重新导入会替换本次轨迹的用户态源码包。

用户自己编译的程序不需要 xv6 工具：直接对其 ELF 执行 `source_map.py <program.elf> --source-root <源码目录> -o <输出.rvs>`。xv6 可用 `programs/xv6/prepare-user-sources.sh` 一次生成磁盘用户程序和内核内嵌 `initcode` 的源码包，详见 [xv6 批量生成说明](../programs/xv6/README.md#跟踪-xv6-用户态源码)。

对于 PIE、共享库或已有加载记录的系统，可以连同这些 `.rvs` 选中一个 JSON 格式的 `.rvsm`。映射文件提供完整的映射时段，导入后直接按周期、取指地址空间和 PC 查找。一个例子如下。

```json
{
  "version": 1,
  "epochs": [
    {
      "root": "0x87fd4000",
      "from": 100,
      "to": 200,
      "segments": [
        {
          "start": "0x40001000",
          "end": "0x40003000",
          "link": "0x1000",
          "sha256": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        }
      ]
    }
  ]
}
```

- `root` 是 Sv39 根页表的物理字节地址，直接寻址用 `null`。
- `from` 和 `to` 是从 1 开始的周期，左闭右开。同一页表根的时段互不重叠。映射发生变化时开启新时段，列出该时段内生效的映射。
- `start` 和 `end` 是左闭右开的运行虚拟地址，`link` 是 `start` 对应的 ELF 虚拟地址。地址按 4 字节对齐，同一时段内的段互不重叠。
- `sha256` 是生成该 `.rvs` 的 ELF 文件的 SHA-256，可用 `sha256sum path/to/program.elf` 得到。使用映射文件时，回放器从所选包中按此指纹选取 ELF，再核对指令字。

### 回放自己的程序

在原有交叉编译选项中加入 `-g`，保留 ELF 的调试信息。ELF 位宽应与模拟器构建一致。以下两条命令使用同一个 ELF，`--source-root` 指向这次构建使用的源码目录。按 ELF 链接地址运行的程序可省略 `--alias`。

```bash
elf=out/my-program.elf
sources=out/sources/my-program
mkdir -p out/sources out/traces
python3 tools/source_map.py "$elf" --source-root "$sources" -o out/sources/my-program.rvs
./build/simulator "$elf" --max-cycles 10000 --trace out/traces/my-program.rvt
```

录制达到周期上限时会报告 `status=timeout`，轨迹仍可导入。先导入 `.rvt`，然后导入 `.rvs`。生成源码包时报告的文件计数可以用来检查是否找到了源码正文。

### Donut 裸机示例

仓库提供的预编译 `donut.elf` 已包含 DWARF 行号，可以用仓库内的 RV64 裸机移植源码直接生成源码包和轨迹。 [移植源码](../programs/testcode/donut/)

```bash
mkdir -p out/sources out/traces
python3 tools/source_map.py programs/testcode/prebuilt/rv64/donut.elf \
  --source-root programs/testcode/donut -o out/sources/donut.rvs
./build/simulator programs/testcode/prebuilt/rv64/donut.elf \
  --stop-pc donut_main --trace out/traces/donut.rvt
```

导入 `donut.rvt` 和 `donut.rvs`，跳到第 `158` 拍，默认 WB 视图会高亮 `donut-rv64.c` 第 `15` 行。运行更长的轨迹时可以把停止符号换成周期上限。

原始算法来自 [Andy Sloane 的文章](https://www.a1k0n.net/2021/01/13/optimizing-donut.html#getting-rid-of-float-too) 和 [GitHub Gist](https://gist.github.com/a1k0n/80f48aa8911fffd805316b8ba8f48e83)。修改移植源码后可用以下命令重编（输入为 `donut-rv64.c`、`uart_runtime.c`、`uart_runtime.h`、`start.S` 和 `link.ld`），再用输出的 `out/donut/donut-debug.elf` 重新生成源码包和轨迹：

```bash
mkdir -p out/donut
riscv64-unknown-elf-gcc -std=c11 -Os -g -ffreestanding -fno-builtin -fno-pie \
  -march=rv64ima_zicsr -mabi=lp64 -mcmodel=medany -msmall-data-limit=0 \
  -nostdlib -nostartfiles -Wl,--no-relax -T programs/testcode/donut/link.ld \
  programs/testcode/donut/start.S programs/testcode/donut/donut-rv64.c \
  programs/testcode/donut/uart_runtime.c \
  -o out/donut/donut-debug.elf
```

## 命令行反汇编

`disasm.py` 逐行打印地址、机器码和汇编。ELF 位宽从文件头读取，裸镜像可以指定 `--xlen` 和 `--base`。浏览器和命令行共用 [`lib/riscv_disasm.js`](lib/riscv_disasm.js) 里的指令表。

```bash
python3 tools/disasm.py programs/testcode/prebuilt/rv64/riscv_tests.elf
python3 tools/disasm.py program.bin --xlen 32 --base 0x80000000
```

## 提交结果差分（Spike）

`spike_compare.py` 用 `--trace` 采集轨迹，再从每拍的 `events` 提取架构事件。每条事件包含 PC、机器码、事件发生前的特权级 `priv`（U=0、S=1、M=3）、寄存器写回、访存地址和内存写入，以及 `cause` 和 `tval`。同一拍既有退休又有中断时，退休事件排在前面。

| `type` | 含义 |
| --- | --- |
| `commit` | 正常退休，`seq` 加 1 |
| `trap` | 同步异常，保留故障指令与 PC，`seq` 不增加 |
| `interrupt` | 指令之间的中断，PC 是恢复地址，`insn=0`，`seq` 不增加 |

原子操作也记录内存写入，LR 和失败的 SC 不产生写掩码。中断的 `cause` 最高位按客户机 XLEN 设置。周期数不参与差分。

默认运行匹配模拟器位宽的 `riscv_tests.elf`，一次完成 RV32 六组或 RV64 七组用例。

```bash
python3 tools/spike_compare.py
```

`--sim` 默认为 `build/simulator`，Spike 从 `PATH` 查找，也可用 `--spike` 指定。Spike 需要以 `--enable-commitlog` 构建。`--suite` 显式选择默认的完整测试。

| 用例入口 | 当前覆盖 |
| --- | --- |
| `test_smoke` | 部分整数运算、乘除法、分支与普通访存 |
| `test_csr` | CSRRW/CSRRS/CSRRC 及立即数形式、零源不写、`mscratch`/`sscratch` 读回 |
| `test_atomic` | 九种 AMO、LR/SC 成功与失败、aq/rl、RV32 的 `.W` 和 RV64 的 `.W/.D` |
| `test_traps` | M 模式 ECALL、EBREAK、只读 CSR 非法写、load 访问异常及地址未对齐，检查 cause/epc/tval 并 MRET 返回 |
| `test_privilege` | M→S→U、S ECALL→M→S、U ECALL 委托到 S 并 SRET 返回、U 访问 M CSR 进入 M、PMP 允许 S/U 访存 |
| `test_interrupt` | MTIP 已待决但全局屏蔽、MRET 开启中断、检查恢复 PC/cause/tval、清除待决条件并返回 |
| `test_sv39`（仅 RV64） | 内核 1 GiB/用户 4 KiB 映射、ELF 代码区外取指、U 模式访存与 LR/SC/AMO、ECALL 委托、页表切换和 load page fault |

每个用例检查自己的结果，并在通过后到达 `test_<用例>_done`，例如 `test_smoke_done`。整套通过后，模拟器停在 `test_done`，Spike 通过 `tohost` 握手退出。参考事件独立从 Spike 的 `-l --log-commits` 日志解析，严格检查复位 PC 序列、事件格式、终点出现次数和事件总数，逐条比较 PC、机器码、特权级、寄存器/内存结果及异常/中断信息。比较结束后还会篡改一次寄存器写回，确认比较器能检出错误。未知日志格式会报错。

CSR 语义通过寄存器读回、异常处理中的 CSR 读取和程序断言检查；目前不直接比较完整 CSR 快照或 Spike 的所有隐式 CSR 写日志。CSR 写日志用于恢复返回指令后的特权级上下文。用例不读取 `cycle`/`time` 等受时间模型影响的计数器，也不覆盖完整 WARL 行为、多核、PLIC 或 UART 中断。

Sv39 用例的提交访存地址保持为 VA。为兼容参考模型的 A/D 处理方式，差分用例预置 A/D 位。硬件自动更新、大页与权限边界、PMP/PMA 和取指或写入缺页由独立 C 测试验证。 [MMU 回归测试](../tests/test_mmu.c)

机器定时中断用例将 `mtimecmp` 设为 0，再通过 MRET 在清空流水线的边界恢复全局中断使能，使两边都在同一条客户机指令之前处理中断；不要求模拟器与 Spike 的定时器频率相同。任意运行中的异步中断注入仍需另行设计对齐机制。

`--elf` 可指定其他具有 `test_done`、`tohost` 和 `fromhost` 符号的测试 ELF。

以 RV64 为例，轨迹写入 `out/traces/spike/rv64/riscv_tests/dut.rvt`，Spike 日志、参考事件和 `run.json` 写入 `out/spike/rv64/riscv_tests/`。使用 `--out DIR` 时，轨迹和日志都放在 `DIR/rv64/riscv_tests/`。重复运行会更新对应文件。

CTest 中的 `tools` 组检查解析器、负向比较和这些预编译程序的运行，无需安装 Spike。真实 Spike 差分需手动执行上述脚本；构建和测试命令见 [README](../README.md#测试)。

`kernel_interrupt.elf` 是两种位宽共用的中断调度演示，由 CTest 验证 MTIP→SSIP、S 模式任务交替运行和 UART→PLIC→SEIP 回显。 [演示源码](../programs/testcode/kernel_interrupt.S)

## xv6 构建补丁

预编译内核和磁盘镜像的运行方式见 [README](../README.md#启动-xv6-不带轨迹)。补丁的固定版本和改动见 [xv6 补丁说明](../programs/xv6/README.md)。
