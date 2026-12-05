OUTPUT_ARCH(riscv)
ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS {
    . = 0x80000000;
    .text : { *(.text.init) *(.text*) } :text
    .rodata : { *(.rodata*) } :text

    . = ALIGN(4096);
    .data : { *(.data*) *(.sdata*) } :data
    .bss (NOLOAD) : {
        *(.bss*) *(.sbss*) *(COMMON)
        . = ALIGN(16);
        . += 16384;
        __stack_top = .;
    } :data
}
