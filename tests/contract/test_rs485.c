/**
 * \file            test_rs485.c
 * \brief           Half-duplex direction, drain and guard contracts
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/rs485/rs485.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

enum { MAX_RECORD = 16, TRANSFER = 2 * (MAX_RECORD + 4) + 1 };

typedef struct {
    uint8_t sent[TRANSFER];
    size_t used;
    size_t limit;
    unsigned changes;
    unsigned probes;
    bool tx;
    bool idle;
    bool direction_failure;
} driver_t;

static xlink_status_t set_direction(void* context, bool transmit) {
    driver_t* driver = context;
    CHECK(transmit != driver->tx);
    if (!transmit) {
        CHECK(driver->idle && driver->probes);
    }
    driver->tx = transmit;
    ++driver->changes;
    return driver->direction_failure ? XLINK_IO : XLINK_OK;
}

static xlink_status_t drained(void* context) {
    driver_t* driver = context;
    CHECK(driver->tx);
    ++driver->probes;
    return driver->idle ? XLINK_OK : XLINK_BUSY;
}

static xlink_status_t write_octets(void* context, const uint8_t* data,
                                   size_t size, size_t* copied) {
    driver_t* driver = context;
    CHECK(driver->tx && size && driver->limit);
    size_t amount = size < driver->limit ? size : driver->limit;
    CHECK(amount <= sizeof(driver->sent) - driver->used);
    memcpy(driver->sent + driver->used, data, amount);
    driver->used += amount;
    *copied = amount;
    return XLINK_OK;
}

int main(void) {
    const uint8_t data[] = {0xc0, 0xdb, 0x6f};
    uint8_t workspace[TRANSFER], expected[TRANSFER];
    size_t expected_count;
    CHECK(xlink_uart_encode(data, sizeof(data), expected, sizeof(expected),
                            &expected_count) == XLINK_OK);
    driver_t driver = {.limit = 1};
    const xlink_rs485_config_t config = {.uart = {workspace, sizeof(workspace),
                                                  MAX_RECORD, write_octets,
                                                  &driver},
                                         .direction = set_direction,
                                         .drained = drained,
                                         .context = &driver,
                                         .enable_us = 2,
                                         .hold_us = 2,
                                         .receive_us = 1};
    xlink_rs485_t bus = {0};
    CHECK(xlink_rs485_init(&bus, &config) == XLINK_OK &&
          xlink_rs485_rx_enabled(&bus));

    const xlink_record_t stale = {data, sizeof(data), 0, 1};
    CHECK(xlink_rs485_submit(&bus, &stale, 0) == XLINK_OK);
    CHECK(xlink_rs485_step(&bus, 1) == XLINK_TIMEOUT && !driver.changes &&
          xlink_rs485_rx_enabled(&bus));

    const xlink_record_t first = {data, sizeof(data), 1, 12};
    CHECK(xlink_rs485_submit(&bus, &first, 1) == XLINK_OK);
    CHECK(xlink_rs485_step(&bus, 2) == XLINK_OK && driver.tx && !driver.used);
    CHECK(!xlink_rs485_rx_enabled(&bus));
    CHECK(xlink_rs485_step(&bus, 3) == XLINK_BUSY && !driver.used);
    CHECK(xlink_rs485_step(&bus, 4) == XLINK_OK && driver.used == 1);
    driver.limit = TRANSFER;
    CHECK(xlink_rs485_step(&bus, 5) == XLINK_OK &&
          driver.used == expected_count &&
          memcmp(driver.sent, expected, expected_count) == 0);
    CHECK(xlink_rs485_step(&bus, 6) == XLINK_BUSY && driver.tx);
    CHECK(xlink_rs485_submit(&bus, &first, 7) == XLINK_BUSY);
    driver.idle = true;
    CHECK(xlink_rs485_step(&bus, 7) == XLINK_OK && driver.tx);
    CHECK(xlink_rs485_step(&bus, 8) == XLINK_BUSY && driver.tx);
    CHECK(xlink_rs485_step(&bus, 9) == XLINK_OK && !driver.tx &&
          !xlink_rs485_rx_enabled(&bus));
    CHECK(xlink_rs485_step(&bus, 10) == XLINK_OK &&
          xlink_rs485_rx_enabled(&bus));

    driver = (driver_t){.limit = 1};
    const xlink_record_t second = {data, sizeof(data), 11, 99};
    CHECK(xlink_rs485_submit(&bus, &second, 11) == XLINK_OK);
    CHECK(xlink_rs485_step(&bus, 11) == XLINK_OK);
    CHECK(xlink_rs485_step(&bus, 13) == XLINK_OK && driver.used == 1);
    driver.limit = TRANSFER;
    CHECK(xlink_rs485_stop(&bus, 14) == XLINK_BUSY && driver.used == 3 &&
          driver.sent[1] == 0xdb && driver.sent[2] == 0xc0 && driver.tx);
    CHECK(xlink_rs485_submit(&bus, &second, 14) == XLINK_CANCELLED);
    CHECK(xlink_rs485_stop(&bus, 15) == XLINK_BUSY && driver.tx);
    driver.idle = true;
    CHECK(xlink_rs485_stop(&bus, 16) == XLINK_BUSY && driver.tx);
    CHECK(xlink_rs485_stop(&bus, 18) == XLINK_BUSY && !driver.tx);
    CHECK(xlink_rs485_stop(&bus, 19) == XLINK_OK &&
          !xlink_rs485_rx_enabled(&bus));

    driver = (driver_t){.limit = 1, .direction_failure = true};
    CHECK(xlink_rs485_init(&bus, &config) == XLINK_OK);
    CHECK(xlink_rs485_submit(&bus, &second, 21) == XLINK_OK);
    CHECK(xlink_rs485_step(&bus, 22) == XLINK_IO && !driver.used && driver.tx &&
          !xlink_rs485_rx_enabled(&bus));
    CHECK(xlink_rs485_stop(&bus, 23) == XLINK_IO);
    xlink_rs485_isolation_t proof = {.uart = {true, false},
                                     .driver_disabled = true};
    CHECK(xlink_rs485_discard(&bus, &proof) == XLINK_DENIED);
    driver.tx = false;
    proof.uart.peer_rx_reset = true;
    CHECK(xlink_rs485_discard(&bus, &proof) == XLINK_OK);
    CHECK(xlink_rs485_init(&bus, &config) == XLINK_OK &&
          xlink_rs485_stop(&bus, 25) == XLINK_OK);
    return 0;
}
