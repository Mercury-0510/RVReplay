/* Sv39 end-to-end check. Tables and copied user code are outside the ELF text window. */
#include "diff_common.h"
#if __riscv_xlen != 64
#error Sv39 requires RV64
#endif
.equ ROOT_KERNEL, 0x80010000
.equ ROOT_USER,   0x80011000
.equ MID_USER,    0x80012000
.equ LEAF_USER,   0x80013000
.equ USER_CODE,   0x80020000
.equ USER_DATA,   0x80021000
.equ USER_VA,     0x40000000

.section .text.init
.globl test_sv39
test_sv39:
    csrw mstatus, zero
    li t0, -1
    srli t0, t0, 2
    csrw pmpaddr0, t0
    li t0, 15
    csrw pmpcfg0, t0
    li t0, 0x2100 /* delegate user ECALL and load page faults */
    csrw medeleg, t0
    lla t0, user_handler
    csrw stvec, t0
    li t0, ROOT_KERNEL
    li t1, 2048
clear_tables:
    sd zero, 0(t0)
    addi t0, t0, 8
    addi t1, t1, -1
    bnez t1, clear_tables
    /* Both roots have a 1 GiB supervisor identity mapping of kernel RAM. */
    li t0, ROOT_KERNEL
    li t1, 0x200000cf /* PA 0x80000000, V/R/W/X/A/D */
    sd t1, 16(t0)
    li t0, ROOT_USER
    sd t1, 16(t0)
    li t1, (MID_USER >> 12) << 10 | 1
    sd t1, 8(t0)
    li t0, MID_USER
    li t1, (LEAF_USER >> 12) << 10 | 1
    sd t1, 0(t0)
    li t0, LEAF_USER
    /* Pre-set A/D for reference models built with either permitted A/D scheme.
     * Hardware A/D updates are checked separately by tests/test_mmu.c. */
    li t1, (USER_CODE >> 12) << 10 | 0x5b /* V/R/X/U/A */
    sd t1, 0(t0)
    li t1, (USER_DATA >> 12) << 10 | 0xd7 /* V/R/W/U/A/D */
    sd t1, 8(t0)
    lla t0, user_code
    li t1, USER_CODE
    lla t2, user_end
copy_user:
    lw t3, 0(t0)
    sw t3, 0(t1)
    addi t0, t0, 4
    addi t1, t1, 4
    bne t0, t2, copy_user
    li t0, USER_DATA
    sd zero, 0(t0)
    li t0, (8 << 60) | (ROOT_KERNEL >> 12)
    csrw satp, t0
    lla t0, supervisor
    csrw mepc, t0
    li t0, 0x800
    csrw mstatus, t0
    mret
supervisor:
    sfence.vma zero, zero
    li t0, (8 << 60) | (ROOT_USER >> 12)
    csrw satp, t0
    sfence.vma zero, zero
    li t0, USER_VA
    csrw sepc, t0
    csrw sstatus, zero
    sret
user_code:
    li t0, USER_VA + 4096
    li t1, 7
    sd t1, 0(t0)
    lr.d t2, (t0)
    sc.d t3, t1, (t0)
    bnez t3, user_fail
    li t1, 5
    amoadd.d.aqrl t3, t1, (t0)
    li t4, 7
    bne t2, t4, user_fail
    bne t3, t4, user_fail
    ld t5, 0(t0)
    li t4, 12
    bne t5, t4, user_fail
user_ecall:
    ecall
user_fail:
    ebreak
user_end:
user_handler:
    csrr a0, scause
    li t0, 8
    bne a0, t0, fail
    csrr a1, sepc
    lla t0, user_ecall
    lla t1, user_code
    sub t0, t0, t1
    li t1, USER_VA
    add t0, t0, t1
    bne a1, t0, fail
    csrr a2, stval
    bnez a2, fail
    li t0, LEAF_USER
    ld t1, 0(t0)
    andi t1, t1, 0x40
    beqz t1, fail
    ld t1, 8(t0)
    andi t1, t1, 0xc0
    li t2, 0xc0
    bne t1, t2, fail
    li t0, (8 << 60) | (ROOT_KERNEL >> 12)
    csrw satp, t0
    sfence.vma zero, zero
    lla t0, page_handler
    csrw stvec, t0
    li t0, USER_VA + 4096
supervisor_fault:
    ld t1, 0(t0) /* user VA is absent in ROOT_KERNEL */
    j fail
page_handler:
    csrr a0, scause
    li t0, 13
    bne a0, t0, fail
    csrr a1, sepc
    lla t0, supervisor_fault
    bne a1, t0, fail
    csrr a2, stval
    li t0, USER_VA + 4096
    bne a2, t0, fail
    li t0, USER_DATA
    ld t1, 0(t0)
    li t2, 12
    bne t1, t2, fail
    finish_case test_sv39_done, test_done
