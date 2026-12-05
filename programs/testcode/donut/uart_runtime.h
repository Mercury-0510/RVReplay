#include <stddef.h>

void uart_init_screen(void);
void uart_putchar(int byte);
void uart_home(void);
int uart_quit_requested(void);
void *fill_bytes(void *dest, int byte, size_t size);
