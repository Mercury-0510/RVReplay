#include "uart.h"
#include <errno.h>
#include <poll.h>
#include <unistd.h>

void sim_uart_init(SimUart *uart)
{
    *uart = (SimUart){.input_fd = -1};
}

void sim_uart_attach(SimUart *uart, int input_fd, FILE *output)
{
    uart->input_fd = input_fd;
    uart->output = output;
    uart->eof = uart->failed = false;
}

int sim_uart_receive(SimUart *uart, uint8_t value)
{
    if (uart->count == UART_RX_CAPACITY)
        return -1;
    uart->rx[(uart->head + uart->count) % UART_RX_CAPACITY] = value;
    uart->count++;
    return 0;
}

void sim_uart_poll(SimUart *uart)
{
    if (uart->input_fd < 0 || uart->eof || uart->failed || uart->count == UART_RX_CAPACITY)
        return;
    struct pollfd fd = {.fd = uart->input_fd, .events = POLLIN};
    int ready = poll(&fd, 1, 0); /* 不阻塞 CPU 与模拟定时器。 */
    if (ready < 0) {
        if (errno != EINTR) uart->failed = true;
        return;
    }
    if (!ready) return;
    if (fd.revents & (POLLERR | POLLNVAL)) {
        uart->failed = true;
        return;
    }
    if (!(fd.revents & (POLLIN | POLLHUP))) return;
    uint8_t bytes[UART_RX_CAPACITY];
    ssize_t count = read(uart->input_fd, bytes, UART_RX_CAPACITY - uart->count);
    if (count == 0) uart->eof = true;
    else if (count < 0) {
        if (errno != EINTR && errno != EAGAIN) uart->failed = true;
    } else {
        for (ssize_t i = 0; i < count; ++i) sim_uart_receive(uart, bytes[i]);
    }
}

int sim_uart_probe(uint64_t addr, unsigned width, int access)
{
    if (access == 2 || access < 0 || access > 2) return -1;
    return addr >= SIM_UART_BASE && addr - SIM_UART_BASE < SIM_UART_SIZE && width == 1 ? 0 : -1;
}

static uint8_t receive_byte(SimUart *uart)
{
    if (!uart->count) return 0;
    uint8_t value = uart->rx[uart->head];
    uart->head = (uart->head + 1) % UART_RX_CAPACITY;
    uart->count--;
    return value;
}

static unsigned interrupt_id(const SimUart *uart)
{
    if ((uart->ier & UART_IER_RX) && uart->count)
        return 4; /* Receive data available has priority over THRE. */
    if ((uart->ier & UART_IER_TX) && uart->tx_pending)
        return 2;
    return 1;
}

int sim_uart_irq(const SimUart *uart)
{
    return interrupt_id(uart) != 1;
}

int sim_uart_read(SimUart *uart, uint64_t addr, uint64_t *value)
{
    switch (addr - SIM_UART_BASE) {
    case 0: *value = uart->lcr & UART_LCR_DLAB ? uart->dll : receive_byte(uart); break;
    case 1: *value = uart->lcr & UART_LCR_DLAB ? uart->dlm : uart->ier; break;
    case 2:
        *value = interrupt_id(uart) | (uart->fcr & 1u ? 0xc0u : 0);
        if ((*value & 0x0fu) == 2)
            uart->tx_pending = false; /* Reading a THRE IIR acknowledges that event only. */
        break;
    case 3: *value = uart->lcr; break;
    case 4: *value = uart->mcr; break;
    case 5: *value = UART_LSR_THRE | UART_LSR_TEMT | (uart->count ? UART_LSR_DR : 0); break;
    case 6: *value = 0; break;
    case 7: *value = uart->scr; break;
    default: return -1;
    }
    return 0;
}

int sim_uart_write(SimUart *uart, uint64_t addr, uint64_t value)
{
    switch (addr - SIM_UART_BASE) {
    case 0:
        if (uart->lcr & UART_LCR_DLAB) { uart->dll = (uint8_t)value; return 0; }
        uart->tx_pending = false; /* THR acknowledges THRE; output completes synchronously. */
        break;
    case 1:
        if (uart->lcr & UART_LCR_DLAB) uart->dlm = (uint8_t)value;
        else
        {
            if (!(uart->ier & UART_IER_TX) && (value & UART_IER_TX))
                uart->tx_pending = true;
            uart->ier = (uint8_t)value & 0x0f;
        }
        return 0;
    case 2:
        if (value & 2u) uart->head = uart->count = 0;
        uart->fcr = (uint8_t)value & 0xc9; /* 清 FIFO 位不锁存；TX 同步完成。 */
        return 0;
    case 3: uart->lcr = (uint8_t)value; return 0;
    case 4: uart->mcr = (uint8_t)value & 0x1f; return 0;
    case 5: case 6: return 0; /* 只读状态寄存器。 */
    case 7: uart->scr = (uint8_t)value; return 0;
    default: return -1;
    }
    if (uart->output && (fputc((uint8_t)value, uart->output) == EOF || fflush(uart->output))) {
        uart->failed = true;
        return -1;
    }
    return 0;
}
