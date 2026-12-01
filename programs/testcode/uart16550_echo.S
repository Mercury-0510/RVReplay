/* 16550 字节寄存器轮询回显；收到换行到达 test_done。 */
.section .text.init
.globl _start, test_done
_start:
    lui t0, 0x10000
    sb zero, 1(t0)
    li t1, 0x80
    sb t1, 3(t0)
    li t1, 3
    sb t1, 0(t0)
    sb zero, 1(t0)
    sb t1, 3(t0)
loop:
    lbu t1, 5(t0)
    andi t1, t1, 1
    beqz t1, loop
    lbu t3, 0(t0)
transmit:
    lbu t1, 5(t0)
    andi t1, t1, 0x20
    beqz t1, transmit
    sb t3, 0(t0)
    li t4, 10
    bne t3, t4, loop
test_done:
    li x31, 1
halt:
    j halt
