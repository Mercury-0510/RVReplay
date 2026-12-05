#include "uart_runtime.h"

enum { UART_DATA = 0, UART_LSR = 5, UART_DATA_READY = 1 };
static volatile unsigned char *const uart = (volatile unsigned char *)0x10000000UL;

void uart_putchar(int byte)
{
    if (byte == '\n')
        uart[UART_DATA] = '\r';
    uart[UART_DATA] = (unsigned char)byte;
}

static void uart_print(const char *text)
{
    while (*text)
        uart_putchar(*text++);
}

void uart_init_screen(void)
{
    uart_print("\033[2J\033[H");
}

void uart_home(void)
{
    uart_print("\033[H");
}

int uart_quit_requested(void)
{
    while (uart[UART_LSR] & UART_DATA_READY)
        if (uart[UART_DATA] == 'q')
            return 1;
    return 0;
}

void *fill_bytes(void *dest, int byte, size_t size)
{
    unsigned char *bytes = dest;
    for (size_t i = 0; i < size; ++i)
        bytes[i] = (unsigned char)byte;
    return dest;
}
