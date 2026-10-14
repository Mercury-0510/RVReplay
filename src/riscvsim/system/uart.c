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
    uart->eof = uart->failed = 0;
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
        if (errno != EINTR) uart->failed = 1;
        return;
    }
    if (!ready) return;
    if (fd.revents & (POLLERR | POLLNVAL)) {
        uart->failed = 1;
        return;
    }
    if (!(fd.revents & (POLLIN | POLLHUP))) return;
    uint8_t bytes[UART_RX_CAPACITY];
    ssize_t count = read(uart->input_fd, bytes, UART_RX_CAPACITY - uart->count);
    if (count == 0) uart->eof = 1;
    else if (count < 0) {
        if (errno != EINTR && errno != EAGAIN) uart->failed = 1;
    } else {
        for (ssize_t i = 0; i < count; ++i) sim_uart_receive(uart, bytes[i]);
    }
}

int sim_uart_probe(uint64_t addr, unsigned width, int access)
{
    if (access == 2 || access < 0 || access > 2) return -1;
    if (addr == SIM_UART_DATA && (width == 1 || width == 4)) return 0;
    return addr == SIM_UART_STATUS && width == 4 && access == 0 ? 0 : -1;
}

int sim_uart_read(SimUart *uart, uint64_t addr, uint64_t *value)
{
    if (addr == SIM_UART_STATUS) {
        *value = UART_TX_READY | (uart->count ? UART_RX_READY : 0) |
            (uart->eof ? UART_RX_EOF : 0);
    } else if (addr == SIM_UART_DATA) {
        *value = 0; /* 空队列读返回 0；先检查 RX_READY 区分 NUL 字符。 */
        if (uart->count) {
            *value = uart->rx[uart->head];
            uart->head = (uart->head + 1) % UART_RX_CAPACITY;
            uart->count--;
        }
    } else return -1;
    return 0;
}

int sim_uart_write(SimUart *uart, uint64_t value)
{
    if (uart->output && (fputc((uint8_t)value, uart->output) == EOF || fflush(uart->output))) {
        uart->failed = 1;
        return -1;
    }
    return 0;
}
