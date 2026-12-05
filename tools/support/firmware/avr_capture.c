/**
 * \file            avr_capture.c
 * \brief           Export a named AVR SRAM mailbox after successful firmware
 * exit
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <errno.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_core.h>
#include <simavr/sim_elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t symbol(const elf_firmware_t* image, const char* name) {
    for (uint32_t i = 0; i < image->symbolcount; ++i) {
        if (strcmp(image->symbol[i]->symbol, name) == 0) {
            return image->symbol[i]->addr;
        }
    }
    return UINT32_MAX;
}

/* The host examines a bounded byte range while the simulated CPU is stopped.
 * The bytes originate from the linked target's completed driver mailbox. */
static int capture(avr_t* cpu, const elf_firmware_t* image, uint32_t mailbox,
                   size_t bytes, const char* path) {
    uint32_t main_pc = symbol(image, "main");
    uint32_t exit_pc = symbol(image, "_exit");
    if (main_pc > cpu->flashend || exit_pc > cpu->flashend ||
        mailbox < UINT32_C(0x800000)) {
        return 1;
    }
    mailbox -= UINT32_C(0x800000);
    if (mailbox <= cpu->ioend || mailbox > cpu->ramend ||
        bytes > cpu->ramend - mailbox + 1U) {
        return 1;
    }
    avr_cycle_count_t started = 0;
    for (unsigned i = 0; i < 1500000U; ++i) {
        if (!started && cpu->pc == main_pc) {
            started = cpu->cycle;
        }
        if (started && cpu->pc == exit_pc) {
            /* R25:R24 contains main's return value at the AVR-GCC CRT exit. */
            if (cpu->data[24] || cpu->data[25] ||
                _avr_sp_get(cpu) != cpu->ramend) {
                return 1;
            }
            FILE* out = fopen(path, "wb");
            if (!out) {
                return 1;
            }
            size_t written = fwrite(cpu->data + mailbox, 1, bytes, out);
            if (fclose(out) != 0 || written != bytes) {
                return 1;
            }
            printf("mailbox bytes=%zu main-to-exit cycles=%llu\n", bytes,
                   (unsigned long long)(cpu->cycle - started));
            return 0;
        }
        if (avr_run(cpu) == cpu_Crashed) {
            break;
        }
    }
    return 1;
}

int main(int argc, char** argv) {
    if (argc != 6) {
        fputs("Usage: avr_capture IMAGE MCU SYMBOL BYTE_COUNT OUTPUT\n",
              stderr);
        return 1;
    }
    char* end;
    errno = 0;
    unsigned long count = strtoul(argv[4], &end, 10);
    elf_firmware_t image = {0};
    if (errno || *end || count == 0 || count > UINT16_MAX ||
        elf_read_firmware(argv[1], &image) != 0) {
        return 1;
    }
    avr_t* cpu = avr_make_mcu_by_name(argv[2]);
    if (!cpu || avr_init(cpu) != 0) {
        return 1;
    }
    cpu->frequency = 16000000;
    cpu->run_cycle_limit = 1;
    avr_load_firmware(cpu, &image);
    int result =
        capture(cpu, &image, symbol(&image, argv[3]), (size_t)count, argv[5]);
    avr_terminate(cpu);
    return result;
}
