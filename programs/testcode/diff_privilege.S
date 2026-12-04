#include "diff_common.h"
.section .text.init
.globl test_privilege
test_privilege:
    lla t0, machine_handler
    csrw mtvec, t0
    lla t0, supervisor_handler
    csrw stvec, t0
    li t0, -1
    srli t0, t0, 2
    csrw pmpaddr0, t0
    li t0, 15
    csrw pmpcfg0, t0
    li t0, 0x100 /* delegate U ECALL */
    csrw medeleg, t0
    li s0, 0
    li s1, 0
    lla t0, supervisor
    csrw mepc, t0
    li t0, 0x800 /* MPP=S */
    csrw mstatus, t0
    mret
supervisor:
    li t0, 0x123
    csrw sscratch, t0
    csrr t1, sscratch
    bne t0, t1, fail
supervisor_ecall:
    ecall
    li t0, 1
    bne s1, t0, fail
    lla t0, user
    csrw sepc, t0
    csrw sstatus, zero /* SPP=U */
    sret
user:
    li a0, 42
user_ecall:
    ecall
    li t0, 1
    bne s0, t0, fail
user_illegal:
    csrr t0, mscratch /* U -> M, illegal CSR access */
    j fail
supervisor_handler:
    csrr a1, scause
    li t0, 8
    bne a1, t0, fail
    csrr a2, sepc
    lla t0, user_ecall
    bne a2, t0, fail
    csrr a3, stval
    bnez a3, fail
    addi a2, a2, 4
    csrw sepc, a2
    addi s0, s0, 1
    sret
supervisor_return:
    csrr a2, mepc
    lla t0, supervisor_ecall
    bne a2, t0, fail
    addi a2, a2, 4
    csrw mepc, a2
    addi s1, s1, 1
    mret
machine_handler:
    csrr a1, mcause
    li t0, 9
    beq a1, t0, supervisor_return
    li t0, 2
    bne a1, t0, fail
    csrr a2, mepc
    lla t0, user_illegal
    bne a2, t0, fail
    csrr a3, mtval
    li t0, 0x340022f3 /* csrr t0, mscratch */
    bne a3, t0, fail
    li t0, 1
    bne s0, t0, fail
    finish_case test_privilege_done, test_interrupt
