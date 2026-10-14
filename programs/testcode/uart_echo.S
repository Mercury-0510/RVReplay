/* 轮询接收并回显；换行或输入 EOF 时到达 test_done。 */
.section .text.init
.globl _start, test_done
_start:
    lui t0, 0x10000
loop:
    lw t1, 4(t0)
    andi t2, t1, 2
    bnez t2, receive
    andi t2, t1, 4
    bnez t2, test_done
    j loop
receive:
    lbu t3, 0(t0)
    sb t3, 0(t0)
    li t4, 10
    bne t3, t4, loop
test_done:
    li x31, 1
halt:
    j halt
