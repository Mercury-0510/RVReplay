# 回放、反汇编与差分工具

Python 脚本只依赖 Python 3 标准库；Spike 差分另需 Spike 可执行文件。先按 [README](../README.md#构建) 构建模拟器，再在项目根目录运行。以下示例使用 RV64 构建，并要求 `ENABLE_TRACE=ON`。

## CPU 数据通路回放

`--trace FILE` 把每拍的流水线状态、控制寄存器和架构事件写入 RVT 无损压缩文件。采集端对字段分列，使用差分变长整数编码，再对数据流做 gzip 压缩。 [RVT 文件格式](../docs/trace-format.md)

```bash
mkdir -p out
./build/sim programs/testcode/prebuilt/rv64/diff_smoke.elf \
  --stop-pc test_done --trace out/cpu-trace.rvt
```

在浏览器直接打开 `tools/trace_view.html`，点击「轨迹 RVT」选择 `out/cpu-trace.rvt`。使用支持 `DecompressionStream` 的浏览器即可离线解码。播放速度以每秒显示的模拟周期数计。拖动时间轴、点击单步按钮或用左右方向键切换周期时，播放会暂停。

汇编窗口先显示轨迹中出现的指令。选取「镜像」可补全 ELF 可执行段或裸镜像的反汇编。裸镜像的首地址取自轨迹的首拍 PC。窗口用 IF、ID、EX、MEM、WB 标记本拍各级的指令。自动跟随默认定位到 IF，点选流水段后跟随该段。取消「自动跟随」可以边播放边滚动浏览。寄存器、锁存值和写回值按 RV32 或 RV64 位宽切换为十六进制、有符号十进制或无符号十进制。地址和机器码采用十六进制。

每条记录描述一个周期。IF 显示本拍取指，ID、EX、MEM、WB 显示在该拍处理或保留的指令，阶段箭头显示时钟边沿的实际传递。结构图里的 PC 是本拍开始的待取指地址，点选 IF 可对照下一拍的 PC。寄存器堆显示该拍写回后的值。普通 load/store 在 WB 执行实际存取，原子操作在 MEM 执行。

导入轨迹时默认不选中流水段。点击流水段可在汇编下方查看锁存值和指令细节，点击空白处可清除选中并收起详情。面板内可滚动，整数寄存器固定排在流水线下方。

流水段和汇编标记用绿色表示前进或退休，珊瑚红表示空闲，琥珀色表示停顿，蓝色表示保留，紫色表示冲刷，深红表示陷阱。蓝色描边标出所选流水段，绿色高亮标出本拍写回的整数寄存器。流水线下方显示本拍停顿或冲刷的原因。

CPI 曲线显示滑动窗口的「周期数 ÷ 退休指令数」。导入时按轨迹总周期数选择窗口，例如 10 万拍选 100 拍，100 万拍选 1000 拍。可在图上方手动修改，点击「自动」恢复按长度选择。窗口为 N 拍时，横轴从第 N+1 拍开始，使用相隔 N 拍的两条记录计算退休数差值。概览从导入时计算的摘要中保留分段峰谷，放大后可查看逐拍曲线。当前拍的读数保留两位小数，窗口内没有指令退休时显示为「—」。

在图上滚动鼠标滚轮或点击「+」「−」可缩放时间轴。放大后可拖动图面或下方的滚动条平移，「全览」恢复完整范围。勾选「跟随当前拍」后，当前拍移出视窗时会自动平移。窗口未满时，游标停在图表左侧。点击图中可跳到对应周期。纵轴随可见 CPI 范围调整刻度，拖动图下沿的手柄可改变图高。

控制状态包括 CSR、中断信号、设备时间和 LR/SC 保留状态。页面可展开 CSR 明细，圆点标记相对上一拍变化的值。RV64 还显示 `satp` 的 Sv39 根页表地址和 TLB 世代。

RVT1 的 gzip 外层会在导入时完整解压。回放保留二进制数据和块索引，按需展开当前查看的数据块，并用索引恢复寄存器和退休计数。长程序可用 `--max-cycles` 限定采集周期数。

## 命令行反汇编

`disasm.py` 逐行打印地址、机器码和汇编。ELF 位宽从文件头读取，裸镜像可以指定 `--xlen` 和 `--base`。浏览器和命令行共用 `riscv_disasm.js` 里的指令表。

```bash
python3 tools/disasm.py programs/testcode/prebuilt/rv64/diff_smoke.elf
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

只运行整数冒烟测试：

```bash
python3 tools/spike_compare.py
```

运行全部差分（RV32 六组，RV64 七组）：

```bash
python3 tools/spike_compare.py --sim build/sim --suite
```

脚本从模拟器 `--help` 自动识别 RV32/RV64，并选择匹配的预编译 ELF。`--sim` 默认为 `build/sim`，Spike 从 `PATH` 查找，也可用 `--spike` 指定；Spike 需要以 `--enable-commitlog` 构建。

| 程序 | 当前覆盖 |
| --- | --- |
| `diff_smoke` | 部分整数运算、乘除法、分支与普通访存 |
| `diff_csr` | CSRRW/CSRRS/CSRRC 及立即数形式、零源不写、`mscratch`/`sscratch` 读回 |
| `diff_atomic` | 九种 AMO、LR/SC 成功与失败、aq/rl；RV32 的 `.W` 和 RV64 的 `.W/.D` |
| `diff_traps` | M 模式 ECALL、EBREAK、只读 CSR 非法写、load 访问异常及地址未对齐；检查 cause/epc/tval 并 MRET 返回 |
| `diff_privilege` | M→S→U、S ECALL→M→S、U ECALL 委托到 S 并 SRET 返回、U 访问 M CSR 进入 M；配置 PMP 允许 S/U 访存 |
| `diff_interrupt` | MTIP 已待决但全局屏蔽、MRET 开启中断、检查恢复 PC/cause/tval、清除待决条件并返回 |
| `diff_sv39`（仅 RV64） | 内核 1 GiB/用户 4 KiB 映射、ELF 代码区外取指、U 模式访存与 LR/SC/AMO、ECALL 委托、页表切换和 load page fault |

每个程序都包含结果检查；失败会进入失败退出路径。模拟器停在 `test_done`，Spike 通过 `tohost` 握手退出。参考事件独立从 Spike 的 `-l --log-commits` 日志解析，严格检查复位 PC 序列、事件格式、终点出现次数和事件总数，逐条比较 PC、机器码、特权级、寄存器/内存结果及异常/中断信息。比较结束后还会篡改一次寄存器写回，确认比较器能检出错误。未知日志格式会报错。

CSR 语义通过寄存器读回、异常处理中的 CSR 读取和程序断言检查；目前不直接比较完整 CSR 快照或 Spike 的所有隐式 CSR 写日志。CSR 写日志用于恢复返回指令后的特权级上下文。用例不读取 `cycle`/`time` 等受时间模型影响的计数器，也不覆盖完整 WARL 行为、多核、PLIC 或 UART 中断。

Sv39 用例的提交访存地址保持为 VA。为兼容参考模型的 A/D 处理方式，差分镜像预置 A/D；硬件自动更新、大页与权限边界、PMP/PMA 和取指/store 缺页等由独立 C 测试验证，见 [Sv39 设计与验证](../docs/sv39.md)。

机器定时中断用例将 `mtimecmp` 设为 0，再通过 MRET 在清空流水线的边界恢复全局中断使能，使两边都在同一条客户机指令之前处理中断；不要求模拟器与 Spike 的定时器频率相同。任意运行中的异步中断注入仍需另行设计对齐机制。

单独运行指定程序：

```bash
python3 tools/spike_compare.py --sim build/sim --elf programs/testcode/prebuilt/rv64/diff_atomic.elf
```

RV32 用 `RISCV_XLEN=32` 构建模拟器后运行相同的 `--suite` 命令即可，或用 `--elf` 指定 `prebuilt/rv32/` 中的程序。`--suite` 与 `--elf` 不能同时使用。

默认产物根目录为 `out/spike/`，可用 `--out` 修改。单程序和完整套件均使用 `<根目录>/rv32|rv64/<程序名>/` 的布局，例如 `out/spike/rv64/diff_atomic/`。每个程序目录包含模拟器事件、Spike 原始日志、解析后的参考事件和 `run.json` 结果统计；重复运行更新同一目录。参数见 `python3 tools/spike_compare.py --help`。

CTest 中的 `tools` 组检查解析器、负向比较和这些预编译程序的运行，无需安装 Spike。真实 Spike 差分需手动执行上述脚本；构建和测试命令见 [README](../README.md#运行与测试)。

`kernel_interrupt.elf` 是两种位宽共用的中断调度演示，由 CTest 验证 MTIP→SSIP、S 模式任务交替运行和 UART→PLIC→SEIP 回显，不加入 Spike 的异步时间对齐差分。运行方式、设备语义和边界见 [内核中断](../docs/interrupts.md)。

## xv6 构建补丁

[rv64ima.patch](../programs/xv6/rv64ima.patch) 将固定 xv6 的内核、汇编和用户程序统一为 RV64IMA、CSR/FENCE.I 扩展和 LP64 ABI，补充 VirtIO MMIO 的 VERSION_1 特性协商，并把启动时的空闲页处理缩减为建立空闲链表。补丁应用和升级见 [启动验收](../docs/xv6-console.md)。
