/**
 * \file            jiaoyang_ram.ld
 * \brief           SRAM1 image layout for the F407 board probe
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
ENTRY(reset_handler)

MEMORY {
    SRAM1 (rwx) : ORIGIN = 0x20000000, LENGTH = 112K
}

PHDRS {
    code PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

__stack_top = ORIGIN(SRAM1) + LENGTH(SRAM1);

SECTIONS {
    .isr_vector : { KEEP(*(.isr_vector)) } > SRAM1 :code
    .text : { *(.text*) *(.rodata*) } > SRAM1 :code
    .ARM.exidx : { *(.ARM.exidx*) } > SRAM1 :code
    .data : { *(.data*) } > SRAM1 :data
    .bss (NOLOAD) : {
        . = ALIGN(4);
        __bss_start = .;
        *(.bss*) *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > SRAM1 :data
}

ASSERT(__bss_end <= __stack_top - 1024, "F407 SRAM image leaves less than 1 KiB for stack")
