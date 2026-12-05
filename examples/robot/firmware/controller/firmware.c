/**
 * \file            firmware.c
 * \brief           Pass external mailbox bytes through the Cortex-M0 controller
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "controller.h"
#include "topology.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* ARM semihosting binary file modes and operations. The emulator owns only
 * this mailbox interchange; the controller links the same C SDK as the host. */
enum {
    SYS_OPEN = 1,
    SYS_CLOSE = 2,
    SYS_WRITE = 5,
    SYS_READ = 6,
    SYS_FLEN = 12
};

static int32_t semihost(uint32_t operation, const void* args) {
    register uint32_t r0 __asm__("r0") = operation;
    register const void* r1 __asm__("r1") = args;
    __asm__ volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
    return (int32_t)r0;
}

static bool transfer_file(uint32_t operation, const char* name, uint8_t* bytes,
                          size_t size) {
    bool reading = operation == SYS_READ;
    uintptr_t open_args[] = {(uintptr_t)name, reading ? 1U : 5U, strlen(name)};
    int32_t file = semihost(SYS_OPEN, open_args);
    if (file < 0) {
        return false;
    }
    uintptr_t args[] = {(uintptr_t)file, (uintptr_t)bytes, size};
    bool complete = (!reading || semihost(SYS_FLEN, &file) == (int32_t)size) &&
                    semihost(operation, args) == 0;
    return semihost(SYS_CLOSE, &file) == 0 && complete;
}

int main(void) {
    uint8_t mailbox[XLINK_COMPACT_RECORD_SIZE], status[ROBOT_RECORD_CAPACITY];
    size_t written;
    if (!transfer_file(SYS_READ, "leaf.bin", mailbox, sizeof(mailbox)) ||
        robot_controller_run(mailbox, sizeof(mailbox), status, sizeof(status),
                             &written) != XLINK_OK ||
        !transfer_file(SYS_WRITE, "status.bin", status, written)) {
        return 1;
    }
    return 0;
}
