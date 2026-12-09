/**
 * \file            ipc_linux.c
 * \brief           Consume Linux IPC queue sizing from an installed SDK
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/ipc.h>

int main(void) {
    size_t bytes;
    return xlink_linux_ipc_bytes(2, 48, &bytes) == XLINK_OK && bytes > 2U * 48U
               ? 0
               : 1;
}
