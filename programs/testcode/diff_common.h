/* Shared pass/fail and HTIF exit for differential programs. */
.macro finish
.globl test_done
test_done:
    li x31, 1
    li t0, 1
    j exit_htif
fail:
    li x31, -1
    li t0, 3
exit_htif:
    lla t1, tohost
#if __riscv_xlen == 64
    sd t0, 0(t1)
#else
    sw t0, 0(t1)
    sw zero, 4(t1)
#endif
halt:
    j halt
.pushsection .tohost,"aw",@progbits
.balign 8
.globl tohost, fromhost
tohost: .dword 0
fromhost: .dword 0
.popsection
.endm
