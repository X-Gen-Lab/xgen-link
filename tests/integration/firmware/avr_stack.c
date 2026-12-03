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
    uint32_t entry = 0, finish = 0;
    for (uint32_t i = 0; i < image.symbolcount; ++i) {
        const avr_symbol_t* symbol = image.symbol[i];
        if (strcmp(symbol->symbol, "main") == 0) {
            entry = symbol->addr;
        } else if (strcmp(symbol->symbol, "_exit") == 0) {
            finish = symbol->addr;
        }
    }
    avr_t* cpu = avr_make_mcu_by_name("atmega328p");
    if (entry == 0 || finish == 0 || cpu == NULL || avr_init(cpu) != 0) {
        return 1;
    }
    cpu->frequency = 16000000;
    avr_load_firmware(cpu, &image);
    uint16_t lowest = cpu->ramend;
    bool in_main = false;
    for (unsigned i = 0; i < 1500000U; ++i) {
        if (cpu->pc == entry) {
            in_main = true;
        }
        if (in_main && cpu->pc == finish) {
            printf("SRAM top=%u min SP=%u observed stack=%u bytes\n",
                   (unsigned)cpu->ramend, (unsigned)lowest,
                   (unsigned)(cpu->ramend - lowest));
            avr_terminate(cpu);
            return 0;
        }
        if (in_main && _avr_sp_get(cpu) < lowest) {
            lowest = _avr_sp_get(cpu);
        }
        if (avr_run(cpu) == cpu_Crashed) {
            break;
        }
    }
    avr_terminate(cpu);
    return 1;
}
