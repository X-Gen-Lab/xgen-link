/**
 * \file            rs485.c
 * \brief           Consume installed half-duplex lifecycle
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/rs485/rs485.h>

static xlink_status_t drive(void* context, bool transmit) {
    (void)context;
    (void)transmit;
    return XLINK_OK;
}

static xlink_status_t drained(void* context) {
    (void)context;
    return XLINK_OK;
}

static xlink_status_t write_octets(void* context, const uint8_t* bytes,
                                   size_t size, size_t* written) {
    (void)context;
    (void)bytes;
    *written = size;
    return XLINK_OK;
}

int main(void) {
    uint8_t storage[17];
    static xlink_rs485_t bus;
    static xlink_rs485_config_t config;
    config.uart.storage = storage;
    config.uart.capacity = sizeof(storage);
    config.uart.max_record = 4;
    config.uart.write = write_octets;
    config.direction = drive;
    config.drained = drained;
    return xlink_rs485_init(&bus, &config) == XLINK_OK &&
                   xlink_rs485_rx_enabled(&bus) &&
                   xlink_rs485_stop(&bus, 0) == XLINK_OK
               ? 0
               : 1;
}
