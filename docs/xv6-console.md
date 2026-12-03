# xv6 启动与 shell 验收

## 固定目标

- 源码：官方 [xv6-riscv](https://github.com/mit-pdos/xv6-riscv/tree/5a1a4d45a44cfba61c0343a2d99c73c3c1790457)，提交 `5a1a4d45a44cfba61c0343a2d99c73c3c1790457`（2024-01-01）。
- 单核 RV64，LP64 ABI，ISA 为 `rv64ima_zicsr_zifencei`，不使用压缩或浮点指令。补丁统一 C、隐式 `.S` 规则、`initcode.S` 及用户程序的编译选项。
- 选择这个版本是因为它仍使用 `CLINT mtime/mtimecmp → M 模式 timervec → SSIP` 路径，启动不需要尚未实现的 Sstc/`stimecmp`。阶段 5 已按此版本接通中断转发与设备时间。
- 入口 `_entry = 0x80000000`，RAM 为 `[0x80000000, 0x88000000)`（128 MiB），UART 为 `0x10000000`，CLINT 的 `mtimecmp`/`mtime` 为 `0x02004000`/`0x0200bff8`。
- PLIC `0x0c000000` 已实现单 hart M/S context；VirtIO MMIO `0x10001000` 通过 IRQ 1 通知磁盘完成，镜像由 `--disk` 指定。

仓库的 `programs/xv6/prebuilt/` 包含 `kernel.elf` 和 `fs.img`，由这份固定源码应用 [RV64IMA 补丁](../programs/xv6/rv64ima.patch) 后用 RISC-V GCC 13.2.0 构建。运行时使用可写的磁盘副本。目录中附有 xv6 的 [许可证](../programs/xv6/prebuilt/LICENSE)。

## 构建与 QEMU 对照

需要 Git、Make、RISC-V GCC/binutils、宿主 GCC、Perl 和 QEMU；模拟器的构建依赖见 [README](../README.md#快速开始)。以下从本项目根目录执行，`out/` 下的第三方源码和产物不纳入版本控制。首次构建：

```bash
mkdir -p out
git clone https://github.com/mit-pdos/xv6-riscv.git out/xv6
git -C out/xv6 checkout 5a1a4d45a44cfba61c0343a2d99c73c3c1790457
git -C out/xv6 apply ../../programs/xv6/rv64ima.patch
make -C out/xv6 -j4 TOOLPREFIX=riscv64-unknown-elf- kernel/kernel fs.img
```

已有相同提交且已应用当前完整补丁的 `out/xv6` 时，直接执行最后一条 `make` 命令即可。[构建补丁](../programs/xv6/rv64ima.patch)统一 ISA/ABI、补充 VirtIO 的 VERSION_1 特性协商，并将冷启动的空闲页初始化缩减为建立空闲链表。此目标包含 CSR 和 FENCE.I 扩展，`SFENCE.VMA` 是特权指令，不由这些编译选项消除。

已应用 ISA 和 VirtIO 补丁的本地源码可以单独追加空闲页改动，再重建内核。

```bash
git -C out/xv6 apply --include='kernel/kalloc.c' ../../programs/xv6/rv64ima.patch
make -C out/xv6 -j4 TOOLPREFIX=riscv64-unknown-elf- kernel/kernel
```

从第 3～5 阶段升级时，若此前只应用了修改 Makefile 的早期补丁，可追加驱动和空闲页部分。

```bash
git -C out/xv6 apply --include='kernel/virtio.h' --include='kernel/virtio_disk.c' \
  --include='kernel/kalloc.c' \
  ../../programs/xv6/rv64ima.patch
make -C out/xv6 -j4 TOOLPREFIX=riscv64-unknown-elf- kernel/kernel fs.img
```

不要重复应用已存在的修改；`git -C out/xv6 apply --reverse --check ../../programs/xv6/rv64ima.patch` 可检查当前完整补丁是否已应用。驱动补丁说明见 [VirtIO 特性协商](virtio.md#固定-xv6-驱动补丁)。

用同一套内核与磁盘在 QEMU 中启动：

```bash
qemu-system-riscv64 -machine virt -bios none \
  -kernel out/xv6/kernel/kernel -m 128M -smp 1 -nographic \
  -global virtio-mmio.force-legacy=false \
  -drive file=out/xv6-run/qemu-fs.img,if=none,format=raw,id=x0 \
  -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
```

运行 QEMU 前，先执行 `mkdir -p out/xv6-run` 和 `cp out/xv6/fs.img out/xv6-run/qemu-fs.img`。看到 `init: starting sh` 和 `$` 后，输入 `echo stage6`、`ls`、`cat README`。Ctrl-A 后按 X 退出 QEMU。

2026-12-01 实测：GCC 13.2.0、QEMU 8.2.2，补充 VERSION_1 协商后的同一内核与同源磁盘副本通过上述三个命令。ISA 固定阶段对内核和 16 个用户 ELF 的反汇编与架构属性检查未发现压缩、浮点扩展或 16 位指令编码。

## 模拟器运行 shell（阶段 6）

预编译内核以 128 MiB RAM 启动。空闲页登记的周期数和到 shell 的实测时间见 [冷启动优化](xv6-boot-optimization.md)。以下复用 `build/` 构建 RV64 Release 模拟器并关闭轨迹。需要保留原配置时，可统一替换为其他目录名。

```bash
cmake -S . -B build -DRISCV_XLEN=64 -DENABLE_TRACE=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
mkdir -p out/xv6-run
run_dir=$(mktemp -d out/xv6-run/session.XXXXXX)
cp programs/xv6/prebuilt/fs.img "$run_dir/fs.img"
./build/sim programs/xv6/prebuilt/kernel.elf --disk "$run_dir/fs.img" \
  --ram-size 134217728 --max-cycles 20000000000
```

完成模拟器构建后，也可以运行 `./xv6-run.sh`。脚本每次从仓库镜像复制一份运行磁盘，并打印副本的路径。需要使用自行构建的 xv6 时，将上面的内核和源磁盘路径换成 `out/xv6/kernel/kernel` 和 `out/xv6/fs.img`。

看到以下输出后再输入命令，启动耗时随宿主速度变化：

```text
xv6 kernel is booting

init: starting sh
$ echo stage6
stage6
$ ls
...
$ cat README
...
$ echo disk-ok > stage6.txt
$ cat stage6.txt
disk-ok
```

这些命令在模拟器中已通过，涉及真实用户进程、系统调用、页表切换、磁盘完成中断和 UART 输入。Ctrl-C 受控退出并打印统计，退出码 130；正常 shell 会一直等待输入，达到周期上限时退出码为 3。`--stop-pc panic` 可用于启动诊断，但命中它只表示停止在 panic 入口。

`--disk` 默认持久化写入指定文件。需要继续使用上一次的磁盘时，传入对应的副本路径。xv6 正常启动使用可写磁盘，`--disk-readonly` 适合设备级只读验证。`--ram-size` 必须覆盖 xv6 的 128 MiB RAM。

## 验收与日志

日常 CTest 使用临时小磁盘。按本页的启动命令使用磁盘副本进入 xv6 shell，再执行上文的基础检查和所需的 `usertests` 用例。此前的验收产物位于 `out/xv6-run/`，包括磁盘副本、控制台日志、运行统计和摘要。

2026-12-03 验证仓库内的预编译包。RV64 Release 模拟器用临时磁盘副本启动到 shell，并通过 `echo`、`ls`、文件写入读回和 Ctrl-C 退出检查。验收前后仓库镜像的 SHA-256 相同。

`usertests NAME` 运行指定用例；本版本的测试驱动在用例前后遍历空闲内存，耗时明显长于基本 shell 命令。完整 `usertests` 或 `usertests -q` 应另行运行并记录结果，定向用例通过不能代表全套通过。设备范围、错误语义和测试方法见 [VirtIO 块设备](virtio.md)。

2026-12-01 定向长测记录：`usertests copyin` 输出 `usertests starting` 后，在等待返回提示符超过 1200 秒时由验收脚本受控停止，尚未输出 `test copyin` 或 `ALL TESTS PASSED`。停止时为 `clock=6260000000`、`disk_reads=93`、`disk_writes=23`、`disk_errors=0`；这些计数不能证明用例通过，也不能仅据此排除内核问题。当前未完成该用例及完整 `usertests` 验证，后续需继续区分空闲内存统计的执行成本和潜在调度问题。

这次未通过记录保存在 `out/xv6-logs/copyin-timeout-console.log`、`copyin-timeout-result.log` 和 `copyin-timeout-summary.json`。基础 shell 验收与长测结果分别记录，`out/xv6-run/summary.json` 对应最近一次独立运行的范围。

这轮长测之后的基础复验被主动中止，`out/xv6-run/summary.json` 记录 `interrupted by user`。此前已完成的基本命令和文件读写记录保留在上述长测日志中。

补充运行反馈：`mkdir` 后已重新出现 `$`，随后执行 `ls` 没有输出。这条组合路径尚未复现定位，不能确定是执行缓慢、文件系统等待、中断或输出问题；当前没有修复结论，需要现场进程状态或退出统计继续调查。它不影响镜像内包含 `mkdir`、`ls` 程序这一事实，也不能由此前单独命令通过推断该组合路径正常。

## 阶段 5 历史记录

实现磁盘之前，内核已越过 PLIC 初始化，在 `virtio_disk_init()` 读取设备标识时触发 load access fault：

```text
scause 0x5
sepc=0x800085bc stval=0x10001000
```

当时 `satp=0x8000000000087fff`，以 `--stop-pc panic` 停止；日志为 `out/xv6-logs/interrupt-console.log` 和 `out/xv6-logs/interrupt-result.log`。这一磁盘阻塞点已在第 6 步解除；当前驱动补丁改变了后续代码布局，旧 PC 只对应当时的内核。

## 阶段 4 历史记录

仅完成 Sv39 时，内核已越过分页启用和 S 模式陷阱安装，在尚未实现的 PLIC 优先级寄存器写入处进入异常处理：

```text
scause 0x7
sepc=0x80008404 stval=0xc000028
```

当时 `satp=0x8000000000087fff`，日志保存在 `out/xv6-logs/sv39-console.log` 和 `out/xv6-logs/sv39-result.log`。这一 PLIC 阻塞点已在阶段 5 解除。

## 阶段 3 历史记录

实现 Sv39 之前，同一内核已能输出启动信息，但在 `kvminithart()` 的第一条 `sfence.vma zero, zero` 停止。当时尚未写入 Sv39 `satp`，S 模式陷阱向量也未安装，模拟器以退出码 1 报告：

```text
trap: pc=0x800016b8 cause=2 tval=0x12000073
```

该非法指令阻塞现已解除。旧日志保存在 `out/xv6-logs/console.log` 和 `out/xv6-logs/result.log`，用于保留阶段 3 的验收依据。
