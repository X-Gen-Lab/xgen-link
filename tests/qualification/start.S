/* Linux user-mode emulator entry and exit for the two freestanding ABIs. */
.section .text.start,"ax"
.global _start
_start:
#if defined(__powerpc64__)
    bcl 20, 31, 1f
1:  mflr 12
    addis 2,12,.TOC.-1b@ha
    addi 2,2,.TOC.-1b@l
    bl xlink_abi_contract
    li 0,1
    sc
#elif defined(__riscv)
    call xlink_abi_contract
    li a7,93
    ecall
#endif
