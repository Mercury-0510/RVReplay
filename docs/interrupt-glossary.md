# 中断缩写与术语

本文配合 [内核中断](interrupts.md) 阅读，按“缩写、中文含义、在本项目中的作用”整理常用名称。寄存器、状态位、指令和普通术语分别说明，便于对照代码查找。

## CPU 与特权模式

| 名称 | 全称或含义 | 在本项目中怎么理解 |
| --- | --- | --- |
| CPU | Central Processing Unit，中央处理器 | 执行客户程序指令的处理器，由模拟器的软件核心实现 |
| hart | Hardware Thread，硬件线程 | 一个独立执行指令的单元；目前只有一个 hart |
| M | Machine，机器模式 | 最高特权级，负责启动和机器定时中断处理 |
| S | Supervisor，监管模式 | xv6 内核主要运行的模式 |
| U | User，用户模式 | 普通用户程序运行的模式 |
| CSR | Control and Status Register，控制与状态寄存器 | CPU 内部保存权限、中断、陷阱和分页配置的寄存器 |
| PC | Program Counter，程序计数器 | 保存指令地址；中断入口需要保存恢复执行的位置 |
| RV32 / RV64 | 32 位 / 64 位 RISC-V 架构 | 决定通用寄存器宽度等规则，也决定中断原因值最高位的位置 |

M、S、U 表示同一个 hart 在不同权限下执行。程序可以通过陷阱和返回指令切换模式，例如用户程序进入内核处理系统调用，再返回用户模式。

## 中断名称的拆读规则

中断位通常由三部分构成：**目标模式 + 中断种类 + 状态**。

| 部分 | 含义 | 示例 |
| --- | --- | --- |
| 开头的 M / S | Machine / Supervisor | 表示机器级或监管级中断 |
| 中间的 T / S / E | Timer / Software / External | 定时器 / 软件 / 外部设备 |
| 末尾 IP | Interrupt Pending，中断待决 | 有一个请求正在等待处理 |
| 末尾 IE | Interrupt Enable，中断使能 | 允许处理相应中断 |

例如 `MTIP = M + T + IP`，表示机器定时中断待决；相应的 `MTIE = M + T + IE` 是它的使能位。

| 待决位 | 全称 | 中文含义 | 本项目中的来源 |
| --- | --- | --- | --- |
| MTIP | Machine Timer Interrupt Pending | 机器定时中断待决 | `mtime >= mtimecmp` |
| MEIP | Machine External Interrupt Pending | 机器外部中断待决 | PLIC 的 M context 通知 |
| SSIP | Supervisor Software Interrupt Pending | S 模式软件中断待决 | 固定 xv6 的 M 模式定时处理程序通过 CSR 设置 |
| STIP | Supervisor Timer Interrupt Pending | S 模式定时中断待决 | 可由 M 软件设置，目前没有独立比较器设备源 |
| SEIP | Supervisor External Interrupt Pending | S 模式外部中断待决 | PLIC 的 S context 通知，也支持 M 软件设置 |
| MSIP | Machine Software Interrupt Pending | 机器软件中断待决 | 本项目尚未实现 |

对应的使能位名称包括 MTIE、MEIE、SSIE、STIE、SEIE。**待决表示“有请求”，使能表示“允许处理”**；实际进入处理程序还要检查全局使能、当前特权级和委托配置。

## 中断与陷阱相关 CSR

寄存器名称开头的 `m`、`s` 分别表示 Machine、Supervisor。成对的名称通常有相似作用，但控制范围和访问权限不同。

| 名称 | 名称含义 | 作用 |
| --- | --- | --- |
| `mstatus` / `sstatus` | M/S status，状态 | 保存全局中断开关、先前模式等状态；`sstatus` 是对应 S 字段的视图 |
| `mip` / `sip` | M/S interrupt pending | 查看中断待决状态；`sip` 暴露已委托的 S 中断位 |
| `mie` / `sie` | M/S interrupt enable | 分别控制各种中断的使能；`sie` 暴露已委托的 S 中断使能位 |
| `mideleg` | Machine interrupt delegation | 把指定中断委托给 S 模式处理 |
| `mepc` / `sepc` | M/S exception program counter | 保存陷阱发生时的指令地址；中断时保存恢复执行的地址 |
| `mcause` / `scause` | M/S trap cause | 保存陷阱原因，最高位区分中断与同步异常 |
| `mtvec` / `stvec` | M/S trap vector | 配置陷阱处理入口和入口模式 |
| `mtval` / `stval` | M/S trap value | 保存故障附加信息，例如出错的访存地址；本项目中断时为零 |
| `mcounteren` / `scounteren` | M/S counter enable | 控制较低特权级能否读取 `time` 等计数器 |

“陷阱”（trap）是进入处理程序这一机制的统称，包含中断和同步异常。定时器通知属于中断；执行非法指令、访问无效地址属于同步异常。

### 状态位与寄存器名称的区别

| 状态位 | 含义 |
| --- | --- |
| MIE / SIE | M/S Interrupt Enable，全局中断使能 |
| MPIE / SPIE | M/S Previous Interrupt Enable，进入陷阱前的相应全局中断使能状态 |
| MPP / SPP | M/S Previous Privilege，陷阱前的特权级信息，供返回时恢复 |

文档中的 **SIE 位**位于 `sstatus/mstatus`，而小写 **`sie` 是一个 CSR**。可以把前者理解为全局开关，把 `sie` 中的 SSIE、SEIE 等理解为各类中断的独立开关。具体投递条件见 [中断选择与精确边界](interrupts.md#中断选择与精确边界)。

## 时间与中断相关指令

| 名称 | 含义与作用 |
| --- | --- |
| `mtime` | Machine time，机器设备时间计数器 |
| `mtimecmp` | Machine time compare，机器时间比较值；达到此值时 MTIP 待决 |
| `time` / `timeh` | 读取时间的 CSR；本项目来自同一个 `mtime`，RV32 的 `timeh` 返回高 32 位 |
| `cycle` | 读取 CPU 周期数的 CSR；单位与设备时间 tick 不同 |
| tick | 定时器计数增加一次的单位；本项目默认每 100 个模拟周期增加一个 tick |
| CLINT | Core-Local Interruptor，核本地中断器 |
| Sstc | S 模式定时器比较扩展，可通过 `stimecmp` 等机制提供 S 定时中断；本项目尚未实现 |
| `stimecmp` | Supervisor time compare，S 模式时间比较寄存器；本项目尚未实现 |
| MRET / SRET | M/S trap return，从对应模式的陷阱处理程序返回，并恢复相关状态 |
| WFI | Wait For Interrupt，等待中断；本项目作为合法提示指令执行，设备时间继续推进 |
| CSRRS / CSRRC | CSR Read and Set / Clear；读取 CSR 旧值，并将指定位置 1 / 清 0，用于修改使能、待决等位 |

CLINT 在此项目中用于描述单 hart 的机器定时器寄存器布局，目前没有实现其中的机器软件中断寄存器。

固定 xv6 使用的路径可这样读：

```text
mtime 达到 mtimecmp
    → MTIP：机器定时中断待决
    → 进入 M 模式的 timervec 处理程序
    → 重新设置定时器，并设置 SSIP
    → 返回后，由 S 模式内核处理软件中断
```

`timervec` 是 xv6 给机器定时中断入口起的函数/汇编标签名。

## PLIC 与设备中断

| 名称 | 全称或含义 | 作用 |
| --- | --- | --- |
| PLIC | Platform-Level Interrupt Controller，平台级中断控制器 | 汇总设备请求，按优先级通知 CPU |
| IRQ | Interrupt Request，中断请求 | 文档中的 IRQ 编号用来标识设备中断源 |
| context | 中断目标上下文 | 本项目 context 0 对应 hart 0 的 M 目标，context 1 对应 S 目标 |
| pending | 待决 | PLIC 已记录、等待领取的请求 |
| enable | 使能 | 某个 context 是否允许接收指定源的请求 |
| threshold | 阈值 | 通知目标时，源优先级必须高于此值 |
| claim | 领取 | 读取寄存器，取得一个待处理源的编号，同时清除其 pending |
| complete | 完成通知 | 写回源编号，通知网关本次处理完成；电平仍高时可再次排队 |
| gateway | 网关 | 控制一个设备源何时能向 PLIC 提交新的请求 |
| probe | 探测 | 只检查访问是否合法，不领取中断，也不消费设备数据 |

UART 的 **IRQ 10** 是 PLIC 的设备源编号；`scause` 中的 **中断原因码 9** 表示 S 模式外部中断。内核先从原因码知道是哪一类中断，再通过 PLIC claim 确定是哪个设备。

## UART 中断与字符收发

| 缩写 | 全称 | 中文含义与作用 |
| --- | --- | --- |
| UART | Universal Asynchronous Receiver/Transmitter | 通用异步收发器；这里连接客户程序与宿主终端 |
| RX / TX | Receive / Transmit | 接收 / 发送 |
| IER | Interrupt Enable Register | UART 中断使能寄存器，控制接收、发送等中断 |
| IIR | Interrupt Identification Register | 中断识别寄存器，查看当前 UART 中断原因 |
| RHR | Receive Holding Register | 接收保持寄存器，读它取得一个收到的字符 |
| THR | Transmit Holding Register | 发送保持寄存器，写它输出一个字符 |
| THRE | Transmit Holding Register Empty | 发送保持寄存器为空，可以接收新字符 |
| FIFO | First In, First Out | 先进先出缓冲，先收到的字符先被读出 |
| DLAB | Divisor Latch Access Bit | 分频锁存器访问位，切换到波特率分频配置；该访问不应答 THRE |

UART 的 IER/IIR 属于外设寄存器，CPU 的 `mie/mip` 属于 CSR。一次接收中断会经过两层控制：UART 先通过 IER 判断是否提出请求，再由 PLIC 和 CPU 的中断配置决定是否进入处理程序。完整串口寄存器表见 [UART 设备](uart.md#寄存器)。

## 访存、流水线与验证工具

| 名称 | 含义与用途 |
| --- | --- |
| RAM | Random Access Memory，随机存取存储器；存放程序、数据和页表 |
| MMIO | Memory-Mapped I/O，内存映射输入输出；用读写地址的方式访问设备寄存器 |
| DMA | Direct Memory Access，直接内存访问；VirtIO 磁盘设备用它直接读写客户机物理 RAM |
| AMO | Atomic Memory Operation，原子内存操作；不可被拆开的读改写操作，本项目在处理中断前等待它完成并退休 |
| IF / ID / EX / MEM / WB | Instruction Fetch / Decode / Execute / Memory Access / Write Back，即取指、译码、执行、访存、写回 |
| 退休（retire） | 指令被确认完成，其架构效果生效；中断事件本身不计入退休指令数 |
| Sv39 | RV64 的 39 位虚拟地址分页方案；细节见 [Sv39 分页](sv39.md) |
| VirtIO | 虚拟化输入输出设备接口；本项目已用它实现块设备与磁盘中断，见 [块设备设计](virtio.md) |
| CLI | Command-Line Interface，命令行接口 |
| CTest | CMake 的测试运行工具，用来执行项目的测试组 |
| ASan / UBSan | AddressSanitizer / UndefinedBehaviorSanitizer；检查内存错误与未定义行为的运行期工具 |

文档中的 QEMU 和 Spike 是参考模拟器的名称：QEMU 用于对照 xv6 的整体启动行为，Spike 用于逐条对比架构执行结果。
