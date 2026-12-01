# 内核中断

首次阅读可先查看 [中断缩写与术语](interrupt-glossary.md)，了解 CSR、MTIP/SSIP/SEIP、PLIC、UART 等名称及寄存器之间的关系。

## 范围与模块

第 5 步实现单 hart 的机器定时中断、S 模式软件/定时/外部中断选择、PLIC 与 UART 接收中断。固定 xv6 使用机器定时器转发 SSIP，不需要 Sstc。第 6 步已将 [VirtIO 块设备](virtio.md)连接到磁盘 IRQ 1。

```text
模拟周期 → mtime / mtimecmp → MTIP → M timervec → 写 SSIP → S 内核时钟处理
宿主 stdin → UART RX / IER → PLIC IRQ 10 → SEIP → S 设备处理 → claim / complete
VirtIO 磁盘设备          → PLIC IRQ 1  ↗
```

模块边界：

| 文件 | 职责 |
| --- | --- |
| [timer.c](../src/riscvsim/system/timer.c) | 设备时间、比较寄存器与 MTIP 电平 |
| [uart.c](../src/riscvsim/system/uart.c) | RX 队列、IER/IIR 和设备中断电平 |
| [plic.c](../src/riscvsim/system/plic.c) | 优先级、待决、使能、阈值及网关状态；不依赖 CPU |
| [machine.c](../src/riscvsim/system/machine.c) | 推进设备时间、连接 UART 与 PLIC、向核心提供硬件电平和时间 |
| [csr.c](../src/riscvsim/core/csr.c) | CSR 视图、读写掩码、特权级/全局使能判断和中断优先级 |
| [core.c](../src/riscvsim/core/core.c)、[commit.c](../src/riscvsim/core/commit.c) | 精确中断边界、陷阱入口、向量地址和返回 |

核心通过 `CoreSetup.interrupt_pending` 取得 MTIP/MEIP/SEIP 位图，通过 `read_time` 取得 64 位设备时间，均复用总线的 `opaque`。未连接回调的嵌入式核心可直接提供 `cpu.interrupt_lines` 和 `cpu.time`。原先只返回布尔值的 `timer_pending` 回调已由位图接口替换。

## 中断选择与精确边界

`mip` 的软件状态与 `cpu.interrupt_lines` 分开保存，读回时合并；设备电平不会因软件 CSR 写入而消失。机器定时和机器外部待决位只读；M 模式可写 SSIP/STIP/SEIP。对 `mip` 的 CSRRS/CSRRC 返回合并值，但读改写的软件基值不包含硬件 SEIP，避免硬件脉冲被误锁存为永久软件中断。

`sie/sip` 只暴露 `mideleg` 已委托的 S 中断位。`sie` 可修改相应使能位；`sip` 仅允许修改已委托的 SSIP，STIP/SEIP 为只读视图。M 模式转发和 S 模式确认 SSIP 均走真实 CSR 指令。

| 目标 | 可投递条件（还需对应 `mie` 与待决位） |
| --- | --- |
| M | 当前在 S/U，或当前为 M 且 MIE=1 |
| S | 已委托，且当前在 U，或当前为 S 且 SIE=1 |

已委托的中断在 M 模式下被屏蔽，不会转为 M 中断。先选可投递的 M 目标，再选 S 目标；同一目标的支持项按 MEIP → MTIP → SEIP → SSIP → STIP 排序。STIP 可由 M 软件置位，没有独立的 `stimecmp` 设备源；未实现 MSIP。

每拍在 WB 前采样设备，保证本拍 CSR 读回看到当前电平；WB 修改 CSR 或 MMIO 后再次采样并重新判断使能。待决中断停止新取指，已进入流水的指令继续排空。多周期 AMO 完成并退休后才进入陷阱；已在 WB 的同步异常、返回指令或权限切换重定向优先。

空流水线的 `fetch_pc` 是恢复 PC，保存为 `mepc/sepc`；中断 `tval=0`，不会计入退休数。陷阱入口保存 MPP/SPP 和 MPIE/SPIE、关闭目标全局使能；`MRET/SRET` 恢复模式与使能。`mtvec/stvec` 支持 Direct=0 和 Vectored=1：向量模式的中断入口为 `BASE + 4*cause`，同步异常仍到 BASE。保留 MODE 归一化为 Direct。`WFI` 继续作为合法提示指令执行，不暂停设备时间。

## 统一设备时间

每个模拟周期先推进定时器，再执行 CPU；流水停顿同样推进设备。默认每 100 个周期增加一个 `mtime` tick，限速只改变宿主等待时间。`time` 和 RV32 的 `timeh` 读取同一 `mtime`，`cycle` 继续读取 CPU 周期。

`mtime`/`mtimecmp` 地址仍为 `0x0200bff8`/`0x02004000`，支持对齐的 64 位访问和 32 位高低半部。对这些寄存器的写入在退休时生效。RV32 的客户机应按高低半部协议读取 64 位时间、更新比较值，模拟器不把多条访存合并为原子操作。

S 访问计数器需相应 `mcounteren` 位，U 还需 `scounteren` 位；默认关闭。中断源与这些计数器访问使能无关。

## PLIC

使用 QEMU virt 的单 hart 地址布局。保留物理区域 `[0x0c000000, 0x0c400000)`，只接受下表中已实现的对齐 32 位数据访问；其他偏移、宽度、取指与 AMO 均产生访问错误，RAM 不得覆盖该区域。

| 地址 | 含义 |
| --- | --- |
| `BASE + 4*id`，id=0..31 | 优先级，低 3 位有效；0 号固定为零 |
| `BASE + 0x1000` | 32 位 pending；写入忽略 |
| `BASE + 0x2000 / 0x2080` | hart 0 的 M/S 使能位图；bit 0 固定为零 |
| `BASE + 0x200000 / 0x201000` | M/S 阈值，范围 0..7 |
| `BASE + 0x200004 / 0x201004` | M/S claim（读）与 complete（写） |

设备调用 `sim_plic_set_level(plic, id, level)` 提供电平。网关在第一次拉高时生成一个请求；源拉低不会撤销已排队请求。每个源最多一个未完成请求，重复拉高不会重复排队。

通知要求 pending、context enable、非零优先级，且优先级严格大于阈值。同优先级选择较小 ID。claim 选择已使能的最高优先级源并原子清 pending，**不受阈值限制**；没有候选返回 0。M/S context 共用 pending，一个请求只能被领取一次。

complete 释放已领取源的网关；若电平仍高则立即重新排队。无效 ID、未使能 ID 和未领取源的完成写入忽略，不产生客户机陷阱。本模型不跟踪领取者身份，完成路径按 context 的当前 enable 判断；服务期间应保持该源使能。`probe` 没有副作用，claim 只在真实 load 退休时发生，被冲刷的访问不会领取中断。

UART 固定连接 IRQ 10，VirtIO 块设备连接 IRQ 1。定向测试可通过公开电平接口注入源电平；真实磁盘完成请求后由设备的 InterruptStatus 提供电平。

## UART 中断

IER bit 0 使能接收数据可用中断，RX 队列非空时持续拉高。IIR 低位返回 `0x04`（RX）、`0x02`（THRE）或 `0x01`（无中断），FIFO 使能时附加 `0xc0`；RX 优先于 THRE。读 IIR 不消费 RX，读 RHR 或清接收 FIFO 才能撤销接收条件。

同步发送模型没有忙等待或发送完成延迟：开启 IER bit 1 时锁存一次 THRE 事件，读取 THRE 对应的 IIR 或写 THR 应答该事件；写 THR 同步输出完成，不再安排发送时钟事件。DLAB 分频锁存访问不应答 THRE，也不改变 IER。线路错误、调制解调器中断、接收超时和 FIFO 触发级别尚未模拟，详见 [UART 说明](uart.md)。

## 复现与验收

按 [CMake 模板](../README.md#构建)开启 `BUILD_TESTING`，运行全部七组测试或只运行中断组：

```bash
ctest --test-dir build --output-on-failure
ctest --test-dir build -R interrupts --output-on-failure
```

[test_interrupts.c](../tests/test_interrupts.c) 覆盖 PLIC 的阈值、优先级、竞争领取、完成与电平重触发，UART 的中断原因和应答，CSR 硬件/软件状态隔离、委托/屏蔽、统一时间和计数器权限，实际 M/S/U 路由、MTIP 转 SSIP、返回状态、向量入口、被冲刷 claim、AMO 排空和同步异常优先。

[kernel_interrupt.S](../programs/testcode/kernel_interrupt.S) 是独立端到端客户机。M 处理程序重设比较值并转发 SSIP，S 处理程序交替调度两个任务入口；任务用独立计数器保存各自进度。UART 中断处理程序逐字回显输入，收到换行且完成至少四次切换后通过。这是最小调度演示，没有实现完整进程寄存器上下文或文件系统。

```bash
printf 'Hi\n' | ./build/sim programs/testcode/prebuilt/rv64/kernel_interrupt.elf \
  --stop-pc test_done --max-cycles 100000
```

输出 `Hi` 后换行，统计为 `status=complete priv=1`（中间还有访存统计），停止时 x31=1。RV32 使用对应镜像；镜像已随源码提供，可用 `make -C programs/testcode XLEN=32` 或 `XLEN=64` 重编。没有换行时程序继续等待；终端交互可增加周期上限并使用 `--throttle`。

Python CLI 回归在两种位宽和轨迹开关下检查回显与正常结束；开启轨迹时还检查两个任务执行、三次外部中断、至少四次 MTIP/SSIP 成对事件以及无同步异常。真实 Spike 套件继续验证已有六组通用用例与 RV64 的 Sv39；此 UART/定时调度演示不做异步时间对齐差分。

2026-12-01 验证记录：RV32/RV64 各通过 31 个中断定向配置；两种位宽 × 轨迹 ON/OFF 的四种构建均通过七组 CTest。RV64 的六组 C 测试通过 AddressSanitizer/UndefinedBehaviorSanitizer，真实 Spike 回归通过 RV32 六组与 RV64 七组。

上述记录是第 5 阶段的独立中断验收。第 6 步接通磁盘后已进入真实 xv6 shell，验证了用户进程执行、磁盘完成中断和终端输入；启动与测试范围见 [启动验收](xv6-console.md)。当前完整 CTest 已扩为八组。

## 规范依据

- [RISC-V PLIC v1.0.0：claim](https://docs.riscv.org/reference/plic/v1.0.0/plic-claims.html)、[complete](https://docs.riscv.org/reference/plic/v1.0.0/plic-completion.html)、[threshold](https://docs.riscv.org/reference/plic/v1.0.0/plic-thresholds.html)。
- [RISC-V 特权架构](https://docs.riscv.org/reference/isa/priv/machine.html)：中断委托、优先级、全局使能、SEIP 的 CSR 读改写及计数器访问规则。
- 固定 xv6 的 [start.c](https://github.com/mit-pdos/xv6-riscv/blob/5a1a4d45a44cfba61c0343a2d99c73c3c1790457/kernel/start.c)、[plic.c](https://github.com/mit-pdos/xv6-riscv/blob/5a1a4d45a44cfba61c0343a2d99c73c3c1790457/kernel/plic.c)、[trap.c](https://github.com/mit-pdos/xv6-riscv/blob/5a1a4d45a44cfba61c0343a2d99c73c3c1790457/kernel/trap.c)；源码获取与固定提交见 [启动验收](xv6-console.md#固定目标)。
