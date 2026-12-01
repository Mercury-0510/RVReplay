/* Single-hart stage-5 acceptance: periodic M timer -> S software interrupt,
 * switch between two S-mode tasks, UART RX -> PLIC -> S external interrupt.
 * No disk, firmware or host interrupt injection is needed. */
#include "diff_common.h"
#if __riscv_xlen == 64
#define LOAD ld
#define SAVE sd
#define SLOT 8
#else
#define LOAD lw
#define SAVE sw
#define SLOT 4
#endif
.equ UART, 0x10000000
.equ MTIME, 0x0200bff8
.equ MTIMECMP, 0x02004000
.equ PLIC, 0x0c000000
.equ SCLAIM, 0x0c201004
.equ INTERVAL, 50

.section .text.init
.globl _start
_start:
    csrw mstatus, zero
    li t0, -1
    srli t0, t0, 2
    csrw pmpaddr0, t0
    li t0, 15
    csrw pmpcfg0, t0
    li t0, 0x202
    csrw mideleg, t0
    li t0, 0x282 /* MTIE, SSIE, SEIE */
    csrw mie, t0
    lla t0, timer_handler
    csrw mtvec, t0
    lla t0, supervisor_handler
    csrw stvec, t0
    lla t0, machine_stack_end
    csrw mscratch, t0
    lla t0, supervisor_stack_end
    csrw sscratch, t0
    li t0, UART
    sb zero, 1(t0)
    li t1, 3
    sb t1, 3(t0)
    li t1, 1 /* RX interrupt only; receive input without clearing the queue. */
    sb t1, 1(t0)
    li t0, PLIC
    sw t1, 40(t0)
    li t0, 0x0c002080
    li t1, 1 << 10
    sw t1, 0(t0)
    li t0, 0x0c201000
    sw zero, 0(t0)
    /* This bounded guest runs before the first 32-bit mtime wrap. */
    li t0, MTIME
    lw t1, 0(t0)
    addi t1, t1, INTERVAL
    li t0, MTIMECMP
    li t2, -1
    sw t2, 0(t0)
    sw zero, 4(t0)
    sw t1, 0(t0)
    lla t0, task_a
    csrw mepc, t0
    li t0, 0x802 /* MPP=S, SIE=1 */
    csrw mstatus, t0
    mret
.globl task_a
task_a:
    addi s4, s4, 1
    j task_a
.globl task_b
task_b:
    addi s5, s5, 1
    j task_b

.balign 4
timer_handler:
    csrrw sp, mscratch, sp
    SAVE t0, -SLOT(sp)
    SAVE t1, -(2*SLOT)(sp)
    SAVE t2, -(3*SLOT)(sp)
    li t0, MTIME
    lw t1, 0(t0)
    addi t1, t1, INTERVAL
    li t0, MTIMECMP
    li t2, -1
    sw t2, 0(t0)
    sw zero, 4(t0)
    sw t1, 0(t0)
    csrsi sip, 2
    LOAD t0, -SLOT(sp)
    LOAD t1, -(2*SLOT)(sp)
    LOAD t2, -(3*SLOT)(sp)
    csrrw sp, mscratch, sp
    mret

.balign 4
supervisor_handler:
    csrrw sp, sscratch, sp
    SAVE t0, -SLOT(sp)
    SAVE t1, -(2*SLOT)(sp)
    SAVE t2, -(3*SLOT)(sp)
    csrr t0, scause
    li t1, 1
    slli t1, t1, (__riscv_xlen - 1)
    ori t2, t1, 9
    beq t0, t2, uart_interrupt
    ori t1, t1, 1
    bne t0, t1, fail
    csrci sip, 2
    addi s6, s6, 1
    /* Demonstration scheduler: task state is held in disjoint s4/s5 counters.
     * Alternate entry PCs; a full OS would save/restore each task's register set. */
    andi t0, s6, 1
    lla t1, task_a
    beqz t0, schedule
    lla t1, task_b
schedule:
    csrw sepc, t1
    li t0, 4
    bltu s6, t0, supervisor_return
    beqz s7, supervisor_return
    beqz s4, fail
    beqz s5, fail
    j pass
uart_interrupt:
    li t0, SCLAIM
    lw t1, 0(t0)
    li t2, 10
    bne t1, t2, fail
    li t0, UART
    lbu t1, 2(t0) /* Acknowledge IIR if necessary; RX stays pending until RHR is read. */
    andi t1, t1, 0x0f
    li t2, 4
    bne t1, t2, fail
    lbu t1, 0(t0)
    sb t1, 0(t0)
    addi s8, s8, 1
    li t2, 10
    bne t1, t2, uart_complete
    li s7, 1
uart_complete:
    li t0, SCLAIM
    li t1, 10
    sw t1, 0(t0)
supervisor_return:
    LOAD t0, -SLOT(sp)
    LOAD t1, -(2*SLOT)(sp)
    LOAD t2, -(3*SLOT)(sp)
    csrrw sp, sscratch, sp
    sret
pass:
    finish

.section .bss
.balign 16
machine_stack:
    .skip 128
machine_stack_end:
supervisor_stack:
    .skip 128
supervisor_stack_end:
