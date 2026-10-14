# UART 终端设备与回显程序设计

## 目的与改动

删除原测试设备的 MMIO 页，改为 8 字节的自定义轮询 UART，使客户程序能够通过 MMIO 与宿主标准输入、标准输出交互。当前设备不兼容 16550，也不产生 UART 中断。

## 寄存器接口

| 地址 | 名称 | 访问与行为 |
| --- | --- | --- |
| `0x10000000` | DATA | 8/32 位读写；读操作取走一个接收字符，写操作输出低 8 位 |
| `0x10000004` | STATUS | 仅 32 位读取；返回以下状态位 |

| 位 | 名称 | 含义 |
| --- | --- | --- |
| bit 0 | TX_READY | 发送就绪，当前实现恒为 1 |
| bit 1 | RX_READY | 接收队列非空 |
| bit 2 | RX_EOF | 宿主输入已结束 |

空队列读取 DATA 返回 0，因此应先检查 RX_READY，以区分空队列与 NUL 字符。EOF 与队列非空可以同时成立，应先处理队列中的字符。设备区域不允许取指，亦不接受 16/64 位访存。

## 宿主连接

- `system/uart.c` 管理 256 字节接收队列，通过 `poll()` 检查输入，通过 `fputc()` 和 `fflush()` 输出字符。
- `main.c` 连接宿主 stdin/stdout；`machine.c` 每 256 个模拟周期轮询输入。普通 MMIO 读写在指令退休时生效，避免错误路径产生设备副作用。
- 保留宿主终端默认设置：通常按回车后才交付整行输入，输入时的屏幕显示来自终端 ECHO；程序输出可能再显示一遍。

## 回显程序

`programs/testcode/uart_echo.S` 的执行流程：

1. 读取 STATUS；有字符则读取 DATA，再写入 DATA 原样输出。
2. 收到换行符（数值 10）后结束；无字符且收到 EOF 时也结束。
3. 在 `test_done` 将 `x31` 置为 1，随后进入无限循环。

`test_done` 是汇编标签；运行时传入 `--stop-pc test_done`，模拟器才会在该处指令退休后停止。程序仅回显第一行，不解析命令。

```bash
printf 'Hi\n' | ./build/sim programs/testcode/prebuilt/rv64/uart_echo.elf --stop-pc test_done
```

预期 stdout 输出 `Hi` 和换行，stderr 统计显示 `status=complete`。RV32 使用 `build-rv32/sim` 和 `prebuilt/rv32/` 下的镜像。

直接交互时，等待输入也会消耗模拟周期；需要按等待时间调大 `--max-cycles`，否则可能先到达运行上限。

## 验证

测试覆盖接收队列、EOF、MMIO 访问权限和错误路径副作用；RV32/RV64 回显镜像已验证。
