/**
 * \file            udp.c
 * \brief           Consume datagram submission from an installed SDK
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/udp/udp.h>

static xlink_status_t write_datagram(void* context, const uint8_t* data,
                                     uint16_t size) {
    if (size != 1 || data[0] != 42) {
        return XLINK_INVALID;
    }
    ++*(unsigned*)context;
    return XLINK_OK;
}

int main(void) {
    static xlink_udp_t binding;
    static xlink_udp_config_t config;
    static xlink_record_t record;
    unsigned writes = 0;
    const uint8_t data = 42;
    config.max_datagram = 32;
    config.write = write_datagram;
    config.io_context = &writes;
    record.data = &data;
    record.size = sizeof(data);
    record.first_us = 1;
    record.deadline_us = 2;
    return xlink_udp_init(&binding, &config) == XLINK_OK &&
                   xlink_udp_submit(&binding, &record, 1) == XLINK_OK &&
                   writes == 1 && xlink_udp_deinit(&binding) == XLINK_OK
               ? 0
               : 1;
}
