/**
 * \file            packet.c
 * \brief           Encode a C11 packet for an external C++17 receiver
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/wire.h>

xlink_status_t consumer_encode(uint8_t* data, size_t capacity, size_t* used) {
    const xlink_msg_t message = {.type = XLINK_DATA,
                                 .source = 1,
                                 .destination = 2,
                                 .session = 3,
                                 .hops = 1,
                                 .port = 17};
    return xlink_wire_encode(&message, data, capacity, used);
}
