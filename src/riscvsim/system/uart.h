#ifndef SIM_UART_H
#define SIM_UART_H
#include <stdint.h>
#include <stdio.h>

/* 自定义轮询 UART，非 16550。 */
#define SIM_UART_BASE UINT32_C(0x10000000)
#define SIM_UART_SIZE 8u
#define SIM_UART_DATA SIM_UART_BASE
#define SIM_UART_STATUS (SIM_UART_BASE + 4)
#define UART_TX_READY 1u /* 发送器可接收字符 */
#define UART_RX_READY 2u /* 接收队列非空 */
#define UART_RX_EOF 4u   /* 宿主机输入已结束 */
#define UART_RX_CAPACITY 256u

typedef struct SimUart {
    uint8_t rx[UART_RX_CAPACITY];
    unsigned head, count;
    int input_fd; /* -1 表示未连接宿主输入 */
    FILE *output; /* 借用流，不负责关闭 */
    int eof, failed;
} SimUart;

void sim_uart_init(SimUart *uart);
void sim_uart_attach(SimUart *uart, int input_fd, FILE *output);
void sim_uart_poll(SimUart *uart);
int sim_uart_receive(SimUart *uart, uint8_t value);
int sim_uart_probe(uint64_t addr, unsigned width, int access);
int sim_uart_read(SimUart *uart, uint64_t addr, uint64_t *value);
int sim_uart_write(SimUart *uart, uint64_t value);
#endif
