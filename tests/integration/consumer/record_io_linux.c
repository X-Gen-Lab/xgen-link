/**
 * \file            record_io_linux.c
 * \brief           Consume the installed Linux record I/O port
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/record_io.h>

int main(void) {
    return xlink_linux_udp_prepare(-1) == XLINK_INVALID ? 0 : 1;
}
