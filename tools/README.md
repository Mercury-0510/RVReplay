# Python 轨迹工具

Python 脚本只依赖 Python 3 标准库；Spike 差分另需 Spike 可执行文件。先按 [README](../README.md#构建) 构建模拟器，再在项目根目录运行。以下示例使用 RV64 构建，并要求 `ENABLE_TRACE=ON`。

## 阶段日志转 CSV

```bash
mkdir -p out
./build/sim programs/testcode/prebuilt/rv64/diff_smoke.elf --stop-pc test_done --stage-trace > out/trace.log
python3 tools/trace_csv.py out/trace.log -o out/trace.csv
```

`trace_csv.py` 只接受原始阶段日志，只输出 CSV，不提供 JSONL 转换、HTML 展示或轨迹比较。
CSV 列固定为 `cycle,stage,pc,insn`，按周期和 IF/ID/EX/MEM/WB 阶段顺序排列；PC 和机器码为十六进制字符串。
空行及 `clock = ..., retired = ...` 汇总行会跳过；无法识别的行、无效数值、重复周期/阶段和没有事件的输入会报错。
输出目录自动创建，同名输出文件会覆盖。退出码：0 成功，2 输入或使用错误。

当前模拟器的运行统计写到 stderr，阶段日志写到 stdout。保持示例中的 `>` 重定向即可；串口字符也写到 stdout，带 UART 输出的日志可能不符合 CSV 工具的阶段行格式。

阶段日志只记录指令所在阶段，不包含寄存器写回值、内存写入值等提交结果。WB 事件也可能是异常指令，不能直接当作退休数。

## 提交结果差分（Spike）

`sim IMAGE --trace-json FILE` 将架构事件写入独立 JSONL 文件，与阶段日志是两种格式。每条记录包含 PC、机器码、事件发生前的特权级 `priv`（U=0、S=1、M=3）、寄存器写回、访存地址和内存写入，以及 `cause`/`tval`。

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

[rv64ima.patch](../programs/xv6/rv64ima.patch) 将固定 xv6 的内核、汇编和用户程序统一为 RV64IMA、CSR/FENCE.I 扩展和 LP64 ABI，并补充现代 VirtIO MMIO 必需的 VERSION_1 特性协商。补丁应用、早期版本升级及 QEMU 对照命令见 [启动验收](../docs/xv6-console.md)。

## xv6 shell 验收

`xv6_smoke.py` 使用已有内核，复制磁盘后启动模拟器，通过宿主 stdin/stdout 检查真实 shell 命令，不加入默认 CTest。建议使用 RV64 Release、轨迹 OFF：

```bash
python3 tools/xv6_smoke.py --sim build/sim
python3 tools/xv6_smoke.py --sim build/sim --usertest copyin
```

默认读取 `out/xv6/kernel/kernel` 和 `out/xv6/fs.img`，将副本与日志保存在 `out/xv6-run/`；可用 `--kernel`、`--disk`、`--out` 修改。依次验证启动 shell、`echo`、`ls`、`cat README`、文件创建和读回；`--usertest` 可重复指定命名用例，并检查该用例确实执行且报告通过。每次运行重新复制磁盘，运行中的写入不会修改源镜像。

`--timeout` 是每次等待提示符的宿主秒数，默认 1200；`--max-cycles` 是整个客户机运行的周期上限，默认 200 亿。完成后发送 SIGINT 并检查受控退出；超时、提前退出或检查失败返回非零。控制台、stderr 和 `summary.json` 保留诊断，详细设备范围及复现条件见 [VirtIO 块设备](../docs/virtio.md)。
