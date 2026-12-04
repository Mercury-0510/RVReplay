#include "diff_common.h"
.section .text.init
.globl test_csr
test_csr:
    li t0, 0x135
    csrw mscratch, t0
    csrr t1, mscratch
    bne t0, t1, fail
    li t2, 0x40
    csrrs t3, mscratch, t2
    bne t0, t3, fail
    csrrc t4, mscratch, t2
    li t5, 0x175
    bne t4, t5, fail
    csrrw t6, mscratch, t2
    bne t6, t0, fail
    csrrwi t0, mscratch, 3
    bne t0, t2, fail
    csrrsi t1, mscratch, 8
    li t2, 3
    bne t1, t2, fail
    csrrci t3, mscratch, 1
    li t4, 11
    bne t3, t4, fail
    csrrs t5, mscratch, zero
    csrrci t6, mscratch, 0
    li t0, 10
    bne t5, t0, fail
    bne t6, t0, fail
    csrw sscratch, t0
    csrr t1, sscratch
    bne t1, t0, fail
    finish_case test_csr_done, test_atomic
