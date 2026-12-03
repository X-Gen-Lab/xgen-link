/**
 * \file            leaf_probe.c
 * \brief           Cortex-M0 best-effort sensor report in one SPI exchange
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "probe.h"
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/wire.h>

enum { PACKET_BYTES = 64, SPI_BYTES = PACKET_BYTES + 4 };

static uint8_t s_tx[SPI_BYTES];

/* Independent Wire codec and CRC-16/CCITT-FALSE envelope, padded to the MTU. */
static const uint8_t s_sample_record[SPI_BYTES] = {
    0x1e, 0x00, 0x11, 0x04, 0x01, 0x12, 0x14, 0x00, 0x01, 0x00, 0x21, 0x01,
    0x07, 0x00, 0x31, 0x00, 0x00, 0x00, 0x08, 0x00, 0x32, 0x03, 0xcc, 0x00,
    0x32, 0x03, 0x01, 0x00, 0x26, 0x6a, 0x7a, 0x38, 0x60, 0xa2};

int main(void) {
    /* Four little-endian readings from the same telemetry contract as ATtiny85:
     * latest, minimum, maximum and count at or above the threshold. */
    const uint16_t readings[] = {818, 204, 818, 1};
    uint8_t payload[sizeof(readings)], packet[PACKET_BYTES];
    for (size_t i = 0; i < sizeof(readings) / sizeof(readings[0]); ++i) {
        payload[2U * i] = (uint8_t)readings[i];
        payload[2U * i + 1U] = (uint8_t)(readings[i] >> 8U);
    }
    const xlink_msg_t report = {.type = XLINK_DATA,
                                .priority = 4,
                                .hops = 1,
                                .source = 20,
                                .destination = 1,
                                .port = 0x121,
                                .sequence = 7,
                                .session = 0x31,
                                .payload = payload,
                                .payload_len = sizeof(payload)};
    size_t size;
    bool passed =
        xlink_wire_encode(&report, packet, sizeof(packet), &size) == XLINK_OK &&
        xlink_spi_encode(packet, size, s_tx, sizeof(s_tx)) == XLINK_OK &&
        memcmp(s_tx, s_sample_record, sizeof(s_tx)) == 0;
    return probe_result(passed, 0);
}
