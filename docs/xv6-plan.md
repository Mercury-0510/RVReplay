# xv6 支持计划

## 目标与现状

项目名统一为 `riscv-sim`。目标是在单核 RV64 模式下启动 xv6-riscv，进入 shell，并运行 `echo`、`ls`、`cat` 等基本命令。保留五级流水线，暂不增加多核或缓存时序。

已完成 RV32/RV64 编译选项、RV64IMA、ELF64 装载、总线原子操作、M/S/U 特权模式、16550 控制台、Sv39、内核中断与 VirtIO 块设备。固定 xv6 已能加载 `init` 和 shell，执行 `echo`、`ls`、`cat`、文件创建与读回，覆盖真实用户进程、系统调用、页表切换和磁盘中断路径。

后续重点是扩大 `usertests` 与长期运行验证，当前不宣称完整测试集或任意新版本 xv6 兼容。实现范围见 [分页说明](sv39.md)、[内核中断](interrupts.md)和[VirtIO 块设备](virtio.md)。

后续测试当前暂缓，仅维护文档与目录；已有验收记录保留，尚未验证的项目继续标注为未验证。

待定位的运行反馈：`mkdir` 返回 shell 提示符后，后续 `ls` 无输出。该组合路径未完成复现和根因定位，需与既有基础命令验收记录区分。

## 实施顺序

| 阶段 | 工作 | 验收条件 |
| --- | --- | --- |
| 1. 固定目标（已完成） | 固定 xv6 提交、单核 RV64、LP64 ABI；统一内核和用户程序的 ISA，检查汇编编译规则及反汇编；确认启动入口和 RAM/MMIO 布局 | 同一内核和 `fs.img` 已在 QEMU 单核环境启动并通过基本 shell 命令 |
| 2. 特权模式（已完成） | 实现 S 模式状态字段与 CSR 别名、`SRET`、异常委托；按当前模式区分 `ECALL` 原因；处理启动所需 PMP/配置寄存器和 `WFI` | M→S 切换，以及 U→S 系统调用→U 返回的小程序通过；较年轻指令无错误副作用 |
| 3. 启动控制台（已完成） | 兼容 16550 UART，连接宿主终端，提供回显程序验证 | xv6 输出启动信息；当时阻塞在 `kvminithart()` 的第一条 `SFENCE.VMA`，已在阶段 4 解除 |
| 4. Sv39（已完成） | 实现三级页表遍历、地址与权限检查、缺页异常、A/D 位和 `SFENCE.VMA`；接入取指、普通访存及原子操作；解除系统取指的初始 ELF 窗口限制 | 页表小程序与 Spike 差分通过内核/用户页表切换；xv6 启用分页后继续运行至 PLIC 初始化 |
| 5. 内核中断（已完成） | 接通 MTIP→SSIP、使能/待决/委托；统一 `time` 与 `mtime`；新增 PLIC 和 UART 中断，预留磁盘 IRQ 1 电平输入 | 定向测试通过触发、屏蔽、优先级、委托与返回；独立客户机验证最小任务切换和中断回显，实际磁盘中断由第 6 阶段接入 |
| 6. 磁盘与 shell（已实现） | VirtIO MMIO 单队列、raw 镜像后端、读写/FLUSH、DMA、PLIC IRQ 1；完善命令行与错误处理 | 已加载 `init` 和 shell，通过基本命令与文件读写；定向 `usertests` 的结果单独记录 |

阶段 3～5 的记录保留各阶段的独立验收依据；第 6 阶段已在模拟器中运行真实 shell。QEMU 对照用于确认同一套客户机镜像可用，不替代模拟器自身的验收。

进度（2026-11-11）：阶段 2 已完成。S 模式 CSR 与别名、S 模式陷阱入口、异常/中断委托、`ECALL` 按特权级区分原因、`SRET`、PMP（TOR/NA4/NAPOT）和 `WFI` 均已实现；`tests/test_core.c` 新增 27 项定向用例，RV32/RV64 双位宽回归通过。

阶段 3 历史验收（2026-12-01）：16550 支持字节寄存器、DLAB 分频锁存、LSR、FIFO 清空与宿主 stdin/stdout；提供 RV32/RV64 的 16550 回显镜像。固定 xv6 提交及 ISA/ABI 后，同一套内核和 `fs.img` 已在 QEMU 单核通过 shell 基本命令；当时模拟器输出 `xv6 kernel is booting` 后，在 `0x800016b8` 的 `SFENCE.VMA`（`0x12000073`）触发非法指令异常。当时 RV32/RV64 × 轨迹 ON/OFF 的五组 CTest 均通过。该阻塞点现已解除。

阶段 4 历史验收（2026-12-01）：Sv39 的三级页表、大小页、权限、A/D 更新、缺页异常与 `SFENCE.VMA` 已接入取指、load/store 和原子操作；新增独立 MMU 测试组。当时 RV32/RV64 × 轨迹 ON/OFF 的六组 CTest 通过，Spike 差分通过 RV32 六组、RV64 七组，其中 Sv39 用例验证了用户空间执行和页表切换。xv6 启用分页后继续运行，在 `plicinit()` 访问 `0x0c000028` 时触发 store access fault，经内核陷阱处理到达 `panic`；此时 `satp=0x8000000000087fff`。此 PLIC 阻塞点已在阶段 5 解除，记录见 [启动验收](xv6-console.md)。

阶段 5 历史验收（2026-12-01）：新增 PLIC 与独立中断测试组，统一 `time`/`mtime`，完善 CSR 中断视图、优先级、委托及精确边界。当时 RV32/RV64 各通过 31 个中断定向配置，四种构建的七组 CTest 和既有 Spike 套件通过；`kernel_interrupt.elf` 通过最小任务切换和 UART 接收中断回显。固定 xv6 越过 PLIC 初始化后，在 `virtio_disk_init()` 读取 `0x10001000` 时触发 load access fault（`scause=5`），尚未到达 `scheduler()`。这一磁盘阻塞点已在第 6 阶段解除。

阶段 6 验收（2026-12-01）：实现 VirtIO MMIO 块设备与宿主镜像后端，连接 DMA 和 PLIC IRQ 1，补充固定 xv6 驱动的 VERSION_1 特性协商。RV32/RV64 各通过 31 个 VirtIO 定向配置，四种构建的八组 CTest、13 组 Spike 差分和 RV64 七组 C 测试的 ASan/UBSan 检查通过。模拟器及 QEMU 的同一新内核均通过 `echo`、`ls`、`cat README`；模拟器另通过文件创建与读回。`usertests copyin` 在等待提示符超过 1200 秒后受控停止，尚未报告具体用例结果，不能视为通过；完整测试集仍待后续验证。日志和复现范围见 [启动验收](xv6-console.md)。

差分维护：CSR、原子操作、同步异常、M/S/U 特权切换、可控 MTIP 及 RV64 Sv39 用例继续回归；异步 UART 和调度演示由 C/CLI 测试验证。运行方式和具体范围见 [轨迹工具](../tools/README.md#提交结果差分spike)。

## 版本约定

- 固定官方提交 `5a1a4d45a44cfba61c0343a2d99c73c3c1790457`，单核 RV64/LP64；[构建补丁](../programs/xv6/rv64ima.patch)将内核、汇编和用户程序统一为 `rv64ima_zicsr_zifencei`，避免压缩和浮点指令。
- 固定版本使用已接通的 `mtimecmp → MTIP → timervec → SSIP`。升级到使用 Sstc/`stimecmp` 的新版本需要另行实现相关 CSR 与中断路径。
- 阶段 4 首版直接遍历页表，当前实现已接入 [Sv39 TLB 和 RAM 快路径](sv39.md#tlb-与-ram-访问快路径)。客体侧另有 [xv6 冷启动优化方案](xv6-boot-optimization.md)。

参考固定版本的 [xv6 启动代码](https://github.com/mit-pdos/xv6-riscv/blob/5a1a4d45a44cfba61c0343a2d99c73c3c1790457/kernel/start.c)和[构建与磁盘配置](https://github.com/mit-pdos/xv6-riscv/blob/5a1a4d45a44cfba61c0343a2d99c73c3c1790457/Makefile)。

## 验证与维护

每阶段先验证小程序，再运行现有八组 CTest（构建时需 `BUILD_TESTING=ON`）。涉及共用核心的修改同时检查 RV32/RV64；涉及轨迹的修改检查 `ENABLE_TRACE=ON/OFF`。启动联调使用固定版本的同一套内核与同源磁盘副本对照 QEMU，并在 [启动验收](xv6-console.md)中维护版本、命令和实际测试范围。
