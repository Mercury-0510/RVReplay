#include "diff_common.h"
.section .text.init
.globl test_interrupt
test_interrupt:
    csrw mstatus, zero
    lla t0, handler
    csrw mtvec, t0
    li s0, 0x02004000
    /* Comparator zero is already pending, independent of timer frequency. */
#if __riscv_xlen == 64
    sd zero, 0(s0)
#else
    sw zero, 4(s0)
    sw zero, 0(s0)
#endif
    li t0, 0x80
    csrw mie, t0
    lla t0, resume
    csrw mepc, t0
    li t0, 0x1880 /* MPP=M, MPIE=1, MIE=0 */
    csrw mstatus, t0
    li s1, 0
    /* MRET flushes the pipeline; interrupt must precede resume. */
    mret
resume:
    li t0, 1
    bne s1, t0, fail
    j passed
handler:
    csrr a0, mcause
    li t0, 1
    slli t0, t0, (__riscv_xlen - 1)
    ori t0, t0, 7
    bne a0, t0, fail
    csrr a1, mepc
    lla t0, resume
    bne a1, t0, fail
    csrr a2, mtval
    bnez a2, fail
    li t0, -1
#if __riscv_xlen == 64
    sd t0, 0(s0)
#else
    sw t0, 0(s0)
    sw t0, 4(s0)
#endif
    addi s1, s1, 1
    mret
passed:
#if __riscv_xlen == 64
    finish_case test_interrupt_done, test_sv39
#else
    finish_case test_interrupt_done, test_done
#endif
