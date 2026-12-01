# UART 设备

## 实现与数据流

[uart.c](../src/riscvsim/system/uart.c) 实现 16550 UART 的寄存器和字符缓冲，[uart.h](../src/riscvsim/system/uart.h) 定义设备状态。数据流为：

```text
接收：宿主 stdin → sim_uart_poll() → rx 队列 → 读取 RHR → 客户程序
发送：客户程序写 THR → sim_uart_write() → 宿主 stdout
```

`rx` 是 256 字节环形队列，`head` 指向下一个要读取的字符，`count` 表示队列中的字符数。`sim_uart_receive()` 将字符放到队尾，`receive_byte()` 从队头取走字符；到达数组末尾后通过取模回到开头。队列满时暂停读取宿主输入，避免覆盖未消费的数据。

[memory.c](../src/riscvsim/system/memory.c) 按地址把总线访问转发到 UART。`sim_uart_probe()` 只检查地址、宽度和访问类型，实际读写由 `sim_uart_read()`、`sim_uart_write()` 处理。客户程序读取 LSR 判断状态，与模拟器调用 `poll()` 检查宿主输入是两件事。

## 寄存器

UART 位于 `0x10000000`，占 8 字节，使用寄存器间隔为 1 的字节读写，与 xv6 的 UART 驱动匹配。拒绝 16/32/64 位访问、取指及原子操作。

| 偏移 | 读取 | 写入 |
| --- | --- | --- |
| 0 | RHR：取走一个接收字符；DLAB=1 时读 DLL | THR：输出低 8 位；DLAB=1 时写 DLL |
| 1 | IER；DLAB=1 时读 DLM | IER 低 4 位；DLAB=1 时写 DLM |
| 2 | IIR：RX=`0x04`、THRE=`0x02`、无中断=`0x01`；FIFO 使能附加 `0xc0` | FCR：保存 FIFO 使能、DMA 和触发级别位；bit 1 清接收 FIFO，bit 2 清发送 FIFO |
| 3 | LCR | LCR，bit 7 为 DLAB |
| 4 | MCR：调制解调器控制 | 保存低 5 位 |
| 5 | LSR：bit 0 接收就绪，bit 5 THR 空，bit 6 发送器空 | 忽略 |
| 6 | MSR：返回 0 | 忽略 |
| 7 | SCR：暂存寄存器 | 保存低 8 位 |

地址为基址加偏移，例如 LSR 位于 `0x10000005`。LCR 的 bit 7 是 DLAB：为 0 时偏移 0/1 用于字符收发和中断配置；为 1 时改为访问波特率分频锁存器 DLL/DLM，读写不会输出字符或消费输入。

发送同步完成，所以 LSR 的 bit 5/6 始终为 1，清发送 FIFO 无额外动作。空 RHR 返回 0，客户程序应先检查 LSR bit 0，以区分空队列与 NUL 字符。宿主 EOF 仅保存在内部，用于停止检查已结束的输入，不映射成 16550 状态位。

保存的波特率、字长、FIFO 触发级别不影响宿主传输时序；接收缓冲使用 256 字节软件队列，不模拟 16 字节硬件 FIFO、线路错误、调制解调器或环回。第 5 阶段已接通 UART → PLIC IRQ 10 → SEIP：IER bit 0 使能 RX 队列非空中断，读 RHR 或清 FIFO 撤销条件；RX 的优先级高于 THRE，读 IIR 不消费接收字符。

IER bit 1 从关闭转为开启时锁存一次 THRE 中断，读取 THRE 对应的 IIR 或写 THR 清除该事件；同步发送没有额外发送完成时钟事件。IER bit 2/3 仍可保存和读回，但没有对应线路或调制解调器中断源。DLAB 访问不改变 IER 或应答中断。PLIC 网关、应答顺序及中断回显示例见 [内核中断](interrupts.md)。

接口依据 [16550 寄存器资料](https://pdos.csail.mit.edu/6.828/2024/lec/16550.pdf)和 [xv6 UART 驱动](https://github.com/mit-pdos/xv6-riscv/blob/5a1a4d45a44cfba61c0343a2d99c73c3c1790457/kernel/uart.c)。

## 宿主连接

[main.c](../src/riscvsim/main.c) 将 UART 连接到 stdin/stdout；`uart.c` 使用 `poll(..., 0)` 检查输入是否就绪，再用 `read()` 读取字符，输出使用 `fputc()` 和 `fflush()`。[machine.c](../src/riscvsim/system/machine.c) 每 256 个模拟周期检查输入，限速模式每拍检查。没有输入时不会阻塞 CPU；MMIO 的实际读写在指令退休时生效，探测和被冲刷的指令不会消费输入或输出字符。

保留宿主终端默认设置：通常按回车后交付整行输入，输入时的屏幕显示来自终端 ECHO。直接交互可使用 `--throttle 10000 --max-cycles 10000000` 留出输入时间。串口 stdout 与模拟统计 stderr 分开；阶段轨迹也使用 stdout，查看纯串口输出时不要开启 `--stage-trace`。

FCR 清接收 FIFO 会丢弃已经到达设备队列的输入，包括初始化之前从宿主管道读入的字节。16550 回显示例不清接收 FIFO，方便用管道验证；xv6 初始化会清 FIFO，交互输入应等启动完成后发送。

## 回显程序与验证

```bash
printf 'Hi\n' | ./build/sim programs/testcode/prebuilt/rv64/uart16550_echo.elf --stop-pc test_done
```

源码为 [uart16550_echo.S](../programs/testcode/uart16550_echo.S)。示例初始化分频锁存器和 LCR，检查 LSR 后收发字符，回显第一行，在换行后将 x31 置为 1，并由 `--stop-pc test_done` 停止。16550 无 EOF 寄存器，输入结束但没有换行时会继续等待，最终可能达到 `--max-cycles` 上限。RV32 使用对应构建的模拟器与 `prebuilt/rv32/` 镜像。

设备测试覆盖 xv6 初始化、DLAB 切换、FIFO 清空、状态、配置寄存器、访问宽度及队列；中断测试覆盖 RX/THRE、优先级、屏蔽、PLIC 领取/完成与 SRET 返回；CLI 覆盖普通回显、中断回显、NUL、无输入时超时和错误路径无串口副作用。xv6 实测见 [启动控制台验收](xv6-console.md)。
