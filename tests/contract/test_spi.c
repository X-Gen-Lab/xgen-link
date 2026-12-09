/**
 * \file            test_spi.c
 * \brief           Fixed-cell SPI geometry, expiry and DMA fences
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/spi/spi.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

enum { MAX_RECORD = 8, CELL = MAX_RECORD + 6 };

static const uint8_t payload[] = {0xc0, 0x01, 0x5a};

typedef struct {
    unsigned attempts;
    bool blocked;
    uint64_t expected_first;
    uint64_t expected_deadline;
} consumer_t;

static xlink_status_t receive(void* context, const xlink_record_t* record) {
    consumer_t* consumer = context;
    CHECK(record->size == sizeof(payload) &&
          memcmp(record->data, payload, sizeof(payload)) == 0);
    CHECK(record->first_us == consumer->expected_first &&
          record->deadline_us == consumer->expected_deadline);
    ++consumer->attempts;
    return consumer->blocked ? XLINK_BUSY : XLINK_OK;
}

static void exchange(const xlink_spi_exchange_t* controller,
                     const xlink_spi_exchange_t* target) {
    CHECK(controller->width == CELL && target->width == CELL);
    memcpy(controller->rx, target->tx, CELL);
    memcpy(target->rx, controller->tx, CELL);
}

int main(void) {
    size_t width = 19;
    CHECK(xlink_spi_capacity(0, &width) == XLINK_INVALID && width == 19);
    CHECK(xlink_spi_capacity(MAX_RECORD, &width) == XLINK_OK && width == CELL);
    uint8_t cells[4][CELL];
    consumer_t consumers[2] = {{0, true, 11, 20}, {0, false, 11, 20}};
    const xlink_spi_config_t configs[2] = {
        {cells[0], cells[1], CELL, 41, 9, MAX_RECORD, receive, &consumers[0]},
        {cells[2], cells[3], CELL, 42, 9, MAX_RECORD, receive, &consumers[1]}};
    xlink_spi_t controller = {0}, target = {0};
    CHECK(xlink_spi_init(&controller, &configs[0]) == XLINK_OK);
    CHECK(xlink_spi_init(&target, &configs[1]) == XLINK_OK);
    const xlink_record_t record = {payload, sizeof(payload), 4, 15};
    CHECK(xlink_spi_submit(&controller, &record, 7) == XLINK_OK);
    CHECK(xlink_spi_submit(&target, &record, 8) == XLINK_OK);
    CHECK(xlink_spi_submit(&target, &record, 8) == XLINK_BUSY);
    xlink_spi_exchange_t a, b;
    CHECK(xlink_spi_begin(&controller, 10, &a) == XLINK_OK);
    CHECK(xlink_spi_begin(&target, 10, &b) == XLINK_OK);
    const uint8_t expected[CELL] = {3, 0, 0xc0, 0x01, 0x5a, 0,    0,
                                    0, 0, 0,    0xe2, 0xa8, 0x4b, 0x88};
    CHECK(memcmp(a.tx, expected, CELL) == 0);
    CHECK(xlink_spi_submit(&controller, &record, 10) == XLINK_BUSY);
    CHECK(xlink_spi_complete(&target, a.ticket, CELL, 11, 12) == XLINK_DENIED);
    exchange(&a, &b);
    CHECK(xlink_spi_complete(&controller, a.ticket, CELL, 11, 12) == XLINK_OK);
    CHECK(xlink_spi_complete(&target, b.ticket, CELL, 11, 13) == XLINK_OK);
    CHECK(xlink_spi_rx_step(&controller, 13) == XLINK_BUSY);
    const xlink_spi_ticket_t old_ticket = a.ticket;
    CHECK(xlink_spi_begin(&controller, 14, &a) == XLINK_BUSY);
    CHECK(xlink_spi_rx_step(&target, 14) == XLINK_OK &&
          xlink_spi_rx_step(&target, 14) == XLINK_NOT_FOUND);
    CHECK(xlink_spi_rx_step(&controller, 20) == XLINK_TIMEOUT &&
          consumers[0].attempts == 1 && consumers[1].attempts == 1);

    const xlink_record_t expiring = {payload, sizeof(payload), 20, 23};
    CHECK(xlink_spi_submit(&controller, &expiring, 20) == XLINK_OK);
    CHECK(xlink_spi_begin(&controller, 23, &a) == XLINK_TIMEOUT);
    CHECK(xlink_spi_begin(&controller, 23, &a) == XLINK_OK);
    CHECK(xlink_spi_begin(&target, 23, &b) == XLINK_OK);
    exchange(&a, &b);
    a.rx[1] = 80;
    CHECK(xlink_spi_complete(&controller, old_ticket, CELL, 23, 24) ==
          XLINK_DENIED);
    CHECK(xlink_spi_complete(&controller, a.ticket, CELL, 23, 24) ==
          XLINK_CORRUPT);
    CHECK(xlink_spi_complete(&target, b.ticket, CELL - 1, 23, 24) ==
          XLINK_CORRUPT);
    CHECK(xlink_spi_rx_step(&target, 24) == XLINK_NOT_FOUND);

    CHECK(xlink_spi_begin(&controller, 24, &a) == XLINK_OK);
    CHECK(xlink_spi_deinit(&controller) == XLINK_BUSY);
    CHECK(xlink_spi_begin(&controller, 24, &b) == XLINK_CANCELLED);
    CHECK(xlink_spi_complete(&controller, a.ticket, 0, 24, 25) ==
          XLINK_CANCELLED);
    CHECK(xlink_spi_deinit(&controller) == XLINK_OK);
    CHECK(xlink_spi_init(&controller, &configs[0]) == XLINK_DENIED);
    xlink_spi_config_t next = configs[0];
    next.generation = 43;
    CHECK(xlink_spi_init(&controller, &next) == XLINK_OK);
    CHECK(xlink_spi_begin(&controller, 26, &b) == XLINK_OK);
    CHECK(xlink_spi_complete(&controller, a.ticket, CELL, 26, 27) ==
          XLINK_DENIED);
    CHECK(xlink_spi_complete(&controller, b.ticket, CELL + 1, 26, 27) ==
          XLINK_CORRUPT);
    CHECK(xlink_spi_deinit(&controller) == XLINK_OK &&
          xlink_spi_deinit(&target) == XLINK_OK);
    return 0;
}
