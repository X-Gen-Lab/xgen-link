/**
 * \file            socketcan_transport.c
 * \brief           Resolve the installed Linux CAN port from C or C++
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/socketcan.h>

int main(void) {
    uint8_t data[XLINK_TRANSPORT_FD_MTU];
    xlink_transport_frame_t frame;
    return xlink_transport_socketcan_read(-1, data, &frame) == XLINK_INVALID
               ? 0
               : 1;
}
