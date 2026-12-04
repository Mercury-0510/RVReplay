#include "diff_common.h"
.section .text.init
.globl test_atomic
test_atomic:
    lla s0, cell
    li t0, -8
    sw t0, 0(s0)
    li t1, 3
    amoadd.w.aqrl t2, t1, (s0)
    bne t2, t0, fail
    amoswap.w t2, t1, (s0)
    amoxor.w.aq t2, t0, (s0)
    amoor.w.rl t2, t1, (s0)
    amoand.w t2, t0, (s0)
    amomin.w t2, t1, (s0)
    amomax.w t2, t0, (s0)
    amominu.w t2, t1, (s0)
    amomaxu.w t2, t0, (s0)
    lr.w.aq t2, (s0)
    sc.w.rl t3, t1, (s0)
    bnez t3, fail
    sc.w t3, t0, (s0)
    beqz t3, fail
    lw t4, 0(s0)
    bne t4, t1, fail
#if __riscv_xlen == 64
    li t0, -0x100000008
    sd t0, 0(s0)
    amoadd.d t2, t1, (s0)
    bne t2, t0, fail
    amoswap.d.aqrl t2, t1, (s0)
    amoxor.d t2, t0, (s0)
    amoor.d t2, t1, (s0)
    amoand.d t2, t0, (s0)
    amomin.d t2, t1, (s0)
    amomax.d t2, t0, (s0)
    amominu.d t2, t1, (s0)
    amomaxu.d t2, t0, (s0)
    lr.d t2, (s0)
    sc.d t3, t1, (s0)
    bnez t3, fail
    sc.d t3, t0, (s0)
    beqz t3, fail
    ld t4, 0(s0)
    bne t4, t1, fail
#endif
    finish_case test_atomic_done, test_traps
.section .data
.balign 8
cell: .dword 0
