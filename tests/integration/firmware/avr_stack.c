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

static bool out_to(const avr_t* cpu, uint32_t pc, uint8_t io) {
    if (pc >= cpu->flashend) {
        return false;
    }
    uint16_t instruction = cpu->flash[pc] | (uint16_t)cpu->flash[pc + 1] << 8U;
    uint16_t opcode = 0xb800U | (uint16_t)(io & 0x30U) << 5U | (io & 0x0fU);
    return (instruction & 0xfe0fU) == opcode;
}

/* AVR-GCC updates both bytes of SP around a page crossing. Between OUT SPH
 * and OUT SPL it may restore SREG. Neither OUT touches stack memory. */
static bool split_sp_write(const avr_t* cpu) {
    uint32_t pc = cpu->pc;
    return !cpu->sreg[S_I] && pc >= 2U &&
           ((out_to(cpu, pc - 2U, 0x3e) &&
             (out_to(cpu, pc, 0x3d) ||
              (out_to(cpu, pc, 0x3f) && out_to(cpu, pc + 2U, 0x3d)))) ||
            (pc >= 4U && out_to(cpu, pc - 4U, 0x3e) &&
             out_to(cpu, pc - 2U, 0x3f) && out_to(cpu, pc, 0x3d)));
}

int main(int argc, char** argv) {
    elf_firmware_t image = {0};
    if (argc < 2 || argc > 4 || elf_read_firmware(argv[1], &image) != 0) {
        return 1;
    }
    uint32_t entry = 0, finish = 0, static_end = 0, measured = 0;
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
        if (argc == 4 && strcmp(symbol->symbol, argv[3]) == 0) {
            measured = symbol->addr;
        }
    }
    avr_t* cpu = avr_make_mcu_by_name(argc >= 3 ? argv[2] : "atmega328p");
    if (entry == 0 || finish == 0 || static_end == 0 ||
        (argc == 4 && measured == 0) || cpu == NULL || avr_init(cpu) != 0 ||
        static_end > cpu->ramend) {
        return 1;
    }
    cpu->frequency = 16000000;
    cpu->run_cycle_limit = 1;
    avr_load_firmware(cpu, &image);
    uint16_t lowest = cpu->ramend;
    bool in_main = false;
    avr_cycle_count_t start = 0;
    avr_cycle_count_t call_start = 0, call_cycles = 0;
    uint16_t call_sp = 0;
    for (unsigned i = 0; i < 1500000U; ++i) {
        if (!in_main && cpu->pc == entry) {
            start = cpu->cycle;
            in_main = true;
        }
        /* The existing endpoint report counts every sampled register value.
         * Explicit MCU trials instead count completed IRQ-disabled SP writes.
         */
        if (in_main && (argc == 2 || !split_sp_write(cpu))) {
            uint16_t sp = _avr_sp_get(cpu);
            /* AVR pushes first, then decrements SP to the next free byte. */
            if ((uint32_t)sp + 1U < static_end || sp > cpu->ramend) {
                break;
            }
            if (sp < lowest) {
                lowest = sp;
            }
            if (argc == 4 && call_cycles == 0) {
                if (call_start == 0 && cpu->pc == measured) {
                    call_start = cpu->cycle;
                    call_sp = sp;
                } else if (call_start != 0 && sp > call_sp) {
                    call_cycles = cpu->cycle - call_start;
                }
            }
            if (cpu->pc == finish) {
                /* AVR-GCC returns main's int in R25:R24 before CRT exit. */
                if (sp != cpu->ramend || lowest == sp || cpu->data[24] != 0 ||
                    cpu->data[25] != 0 || (argc == 4 && call_cycles == 0)) {
                    break;
                }
                printf("stack top=%#x lowest=%#x static end=%#x observed=%u "
                       "bytes\n",
                       (unsigned)cpu->ramend, (unsigned)lowest,
                       (unsigned)static_end, (unsigned)(cpu->ramend - lowest));
                if (argc >= 3) {
                    printf("main-to-exit cycles=%llu\n",
                           (unsigned long long)(cpu->cycle - start));
                }
                if (argc == 4) {
                    printf("first-call cycles=%llu\n",
                           (unsigned long long)call_cycles);
                }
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
