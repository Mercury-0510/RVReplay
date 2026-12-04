/* RV32/RV64IMA。每条源寄存器都显式初始化，避免复位后的未知值混进差分比较。 */
#include "diff_common.h"
.section .text.init
.globl _start, test_smoke
_start:
test_smoke:
    lla x4, smoke_scratch
    addi x1, x0, -13
    addi x2, x0, 5
    add x3, x1, x2
    sw x3, 0(x4)
    lw x5, 0(x4)
    bne x3, x5, fail
    sb x1, 4(x4)
    lb x6, 4(x4)
    lbu x7, 4(x4)
    sh x1, 6(x4)
    lh x8, 6(x4)
    lhu x9, 6(x4)
    mul x10, x1, x2
    mulh x11, x1, x2
    mulhsu x12, x1, x2
    mulhu x13, x1, x2
    div x14, x1, x2
    divu x15, x1, x2
    rem x16, x1, x2
    remu x17, x1, x2
    addi x18, x0, 3
loop:
    addi x18, x18, -1
    bne x18, x0, loop
    jal x19, target
    sw x0, 0(x4) /* wrong path */
target:
    lla x20, test_smoke_done
    jalr x21, x20, 0
    finish_case test_smoke_done, test_csr

.section .bss
.balign 8
smoke_scratch:
    .zero 8
