#ifndef SIM_UART_H
#define SIM_UART_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* 16550 字节寄存器接口。 */
#define SIM_UART_BASE UINT32_C(0x10000000)
#define SIM_UART_SIZE 8u
#define UART_RX_CAPACITY 256u

#define UART_LCR_DLAB 0x80u
#define UART_LSR_DR 0x01u
#define UART_LSR_THRE 0x20u
#define UART_LSR_TEMT 0x40u
#define UART_IER_RX 0x01u
#define UART_IER_TX 0x02u

typedef struct SimUart {
    uint8_t rx[UART_RX_CAPACITY];
    unsigned head, count;
    int input_fd; /* -1 表示未连接宿主输入 */
    FILE *output; /* 借用流，不负责关闭 */
    bool eof, failed;
    uint8_t ier, fcr, lcr, mcr, scr, dll, dlm;
    bool tx_pending; /* THRE interrupt latch; synchronous TX never stalls. */
} SimUart;

void sim_uart_init(SimUart *uart);
void sim_uart_attach(SimUart *uart, int input_fd, FILE *output);
void sim_uart_poll(SimUart *uart);
int sim_uart_receive(SimUart *uart, uint8_t value);
int sim_uart_irq(const SimUart *uart);
int sim_uart_probe(uint64_t addr, unsigned width, int access);
int sim_uart_read(SimUart *uart, uint64_t addr, uint64_t *value);
int sim_uart_write(SimUart *uart, uint64_t addr, uint64_t value);
#endif
