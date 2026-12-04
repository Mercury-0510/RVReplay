#include "diff_common.h"
.section .text.init
.globl test_traps
test_traps:
    lla t0, handler
    csrw mtvec, t0
    li s0, 0
    li s1, 11
    li s2, 0
    lla s3, fault_ecall
fault_ecall:
    ecall
    li s1, 3
    lla s3, fault_break
    mv s2, s3
fault_break:
    ebreak
    li s1, 2
    lla s3, fault_readonly
    li s2, 0xf1401073 /* csrw mhartid, zero */
fault_readonly:
    csrw mhartid, zero
    li s1, 5
    li s2, 0
    lla s3, fault_access
fault_access:
    lw t0, 0(zero)
    li s1, 4
    li s2, 1
    lla s3, fault_alignment
fault_alignment:
    lw t0, 1(zero)
    li t0, 5
    bne s0, t0, fail
    j passed
handler:
    csrr a0, mcause
    csrr a1, mepc
    csrr a2, mtval
    bne a0, s1, fail
    bne a1, s3, fail
    bne a2, s2, fail
    addi s0, s0, 1
    addi a1, a1, 4
    csrw mepc, a1
    mret
passed:
    finish_case test_traps_done, test_privilege
