/**
 * \file            cortex_m0.c
 * \brief           Semihosted reference startup for QEMU microbit
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdint.h>
extern uint8_t __data_load[], __data_start[], __data_end[];
extern uint8_t __bss_start[], __bss_end[], __stack_top[];
extern int main(void);

static void semihost(uint32_t op, const void* arg) {
    register uint32_t r0 __asm__("r0") = op;
    register const void* r1 __asm__("r1") = arg;
    __asm__ volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
}

void xlink_console_put(char ch) {
    semihost(3, &ch);
}

void Reset_Handler(void) {
    const uint8_t* src = __data_load;
    for (uint8_t* dst = __data_start; (uintptr_t)dst < (uintptr_t)__data_end;
         ++dst) {
        *dst = *src++;
    }
    for (uint8_t* dst = __bss_start; (uintptr_t)dst < (uintptr_t)__bss_end;
         ++dst) {
        *dst = 0;
    }
    uint32_t result[] = {0x20026, (uint32_t)main()};
    semihost(0x20, result);
    for (;;) {
    }
}

__attribute__((section(".isr_vector"), used)) static const struct {
    const void* stack;
    void (*reset)(void);
} s_vectors = {__stack_top, Reset_Handler};
