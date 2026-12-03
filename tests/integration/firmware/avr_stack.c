/**
 * \file            avr_stack.c
 * \brief           Observe the stack pointer of the Tiny receiver in simavr
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <simavr/sim_avr.h>
#include <simavr/sim_core.h>
#include <simavr/sim_elf.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
    elf_firmware_t image = {0};
    if (argc != 2 || elf_read_firmware(argv[1], &image) != 0) {
        return 1;
    }
    uint32_t entry = 0, finish = 0, static_end = 0;
    for (uint32_t i = 0; i < image.symbolcount; ++i) {
        const avr_symbol_t* symbol = image.symbol[i];
        if (strcmp(symbol->symbol, "main") == 0) {
            entry = symbol->addr;
        } else if (strcmp(symbol->symbol, "_exit") == 0) {
            finish = symbol->addr;
        } else if (strcmp(symbol->symbol, "__bss_end") == 0) {
            /* AVR ELF encodes SRAM symbols in a separate 0x800000 space. */
            static_end = symbol->addr - UINT32_C(0x800000);
        }
    }
    avr_t* cpu = avr_make_mcu_by_name("atmega328p");
    if (entry == 0 || finish == 0 || static_end == 0 || cpu == NULL ||
        avr_init(cpu) != 0 || static_end > cpu->ramend) {
        return 1;
    }
    cpu->frequency = 16000000;
    cpu->run_cycle_limit = 1;
    avr_load_firmware(cpu, &image);
    uint16_t lowest = cpu->ramend;
    bool in_main = false;
    for (unsigned i = 0; i < 1500000U; ++i) {
        if (cpu->pc == entry) {
            in_main = true;
        }
        if (in_main) {
            uint16_t sp = _avr_sp_get(cpu);
            /* AVR pushes first, then decrements SP to the next free byte. */
            if ((uint32_t)sp + 1U < static_end || sp > cpu->ramend) {
                break;
            }
            if (sp < lowest) {
                lowest = sp;
            }
            if (cpu->pc == finish) {
                /* AVR-GCC returns main's int in R25:R24 before CRT exit. */
                if (sp != cpu->ramend || lowest == sp || cpu->data[24] != 0 ||
                    cpu->data[25] != 0) {
                    break;
                }
                printf("stack top=%#x lowest=%#x static end=%#x observed=%u "
                       "bytes\n",
                       (unsigned)cpu->ramend, (unsigned)lowest,
                       (unsigned)static_end, (unsigned)(cpu->ramend - lowest));
                avr_terminate(cpu);
                return 0;
            }
        }
        if (avr_run(cpu) == cpu_Crashed) {
            break;
        }
    }
    avr_terminate(cpu);
    return 1;
}
