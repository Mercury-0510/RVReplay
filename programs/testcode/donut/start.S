.section .text.init, "ax"
.globl _start, donut_done
_start:
    la sp, __stack_top
    call uart_init_screen
    call donut_main
donut_done:
    nop
    j donut_done
