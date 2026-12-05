/**
 * \file            test_uart.c
 * \brief           Framing, stream backpressure and abort boundaries
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/uart/uart.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

typedef struct {
    const uint8_t* expected;
    uint16_t length;
    uint64_t first;
    uint64_t end;
    unsigned offers;
    unsigned copies;
    bool busy;
} accepted_t;

static xlink_status_t accept(void* context, const xlink_record_t* record) {
    accepted_t* sample = context;
    ++sample->offers;
    CHECK(record->size == sample->length && record->first_us == sample->first &&
          record->deadline_us == sample->end &&
          memcmp(record->data, sample->expected, sample->length) == 0);
    if (sample->busy) {
        return XLINK_BUSY;
    }
    ++sample->copies;
    return XLINK_OK;
}

static void receive_and_expire(void) {
    static const uint8_t data[] = {0, 0xc0, 0xdb, 0xff, 4};
    uint8_t encoded[32];
    size_t size, used;
    CHECK(xlink_uart_encode(data, sizeof(data), encoded, sizeof(encoded),
                            &size) == XLINK_OK);
    CHECK(encoded[0] == 0 && encoded[1] == 0xdb && encoded[2] == 0xdc &&
          encoded[3] == 0xdb && encoded[4] == 0xdd &&
          encoded[size - 1] == 0xc0);

    accepted_t sample = {data, sizeof(data), 10, 25, 0, 0, true};
    uint8_t store[9];
    const xlink_uart_rx_config_t config = {store, sizeof(store), sizeof(data),
                                           15,    accept,        &sample};
    xlink_uart_rx_t rx = {0};
    CHECK(xlink_uart_rx_init(&rx, &config) == XLINK_OK);
    for (size_t i = 0; i + 1 < size; ++i) {
        CHECK(xlink_uart_rx_feed(&rx, encoded + i, 1, 10, 11, &used) ==
                  XLINK_OK &&
              used == 1 && sample.offers == 0);
    }
    CHECK(xlink_uart_rx_feed(&rx, encoded + size - 1, 1, 12, 12, &used) ==
              XLINK_BUSY &&
          used == 1 && sample.offers == 1);
    CHECK(xlink_uart_rx_feed(&rx, encoded, size, 12, 13, &used) == XLINK_BUSY &&
          used == 0 && sample.copies == 0);
    sample.busy = false;
    CHECK(xlink_uart_rx_feed(&rx, encoded, size, 13, 14, &used) == XLINK_OK &&
          used == 0 && sample.copies == 1);
    sample.first = 13;
    sample.end = 28;
    sample.busy = true;
    CHECK(xlink_uart_rx_feed(&rx, encoded, size, 13, 14, &used) == XLINK_BUSY &&
          used == size && sample.offers == 4);
    CHECK(xlink_uart_rx_feed(&rx, encoded, size, 27, 28, &used) ==
              XLINK_TIMEOUT &&
          used == 0 && sample.offers == 4);
    CHECK(xlink_uart_rx_deinit(&rx) == XLINK_OK);
}

static void corrupted_and_resync(void) {
    const uint8_t data[] = "123456789";
    const uint8_t expected[] = {'1', '2', '3',  '4',  '5',  '6',  '7',
                                '8', '9', 0x83, 0x92, 0x06, 0xe3, 0xc0};
    uint8_t encoded[60];
    size_t size = 55;
    CHECK(xlink_uart_capacity(9, &size) == XLINK_OK && size == 27);
    memset(encoded, 0xa5, sizeof(encoded));
    size = 55;
    CHECK(xlink_uart_encode(data, 9, encoded, 13, &size) == XLINK_NO_SPACE &&
          size == 55 && encoded[0] == 0xa5);
    CHECK(xlink_uart_encode(data, 9, encoded, 14, &size) == XLINK_OK &&
          size == sizeof(expected) && memcmp(encoded, expected, size) == 0);
    memcpy(encoded + size, encoded, size);
    encoded[0] ^= 1;
    uint8_t store[13];
    accepted_t result = {data, 9, 7, 17, 0, 0, false};
    const xlink_uart_rx_config_t config = {store, sizeof(store), 9,
                                           10,    accept,        &result};
    xlink_uart_rx_t rx = {0};
    CHECK(xlink_uart_rx_init(&rx, &config) == XLINK_OK);
    size_t used;
    CHECK(xlink_uart_rx_feed(&rx, encoded, 2 * size, 7, 8, &used) ==
              XLINK_CORRUPT &&
          used == size && result.offers == 0);
    CHECK(xlink_uart_rx_feed(&rx, encoded + used, size, 7, 8, &used) ==
              XLINK_OK &&
          used == size && result.copies == 1);
    const uint8_t bad[] = {2, 0xdb, 3, 0xc0, 0xdb, 0xc0};
    CHECK(xlink_uart_rx_feed(&rx, bad, sizeof(bad), 9, 9, &used) ==
              XLINK_CORRUPT &&
          used == 3);
    CHECK(xlink_uart_rx_feed(&rx, bad + 3, 3, 9, 9, &used) == XLINK_CORRUPT &&
          used == 3 && result.copies == 1);
    CHECK(xlink_uart_rx_feed(&rx, expected, 2, 9, 10, &used) == XLINK_OK &&
          used == 2);
    CHECK(xlink_uart_rx_feed(&rx, expected + 2, size - 2, 11, 19, &used) ==
              XLINK_TIMEOUT &&
          used == 0);
    CHECK(xlink_uart_rx_feed(&rx, expected + 2, size - 2, 11, 19, &used) ==
              XLINK_OK &&
          used == size - 2 && result.copies == 1);
    CHECK(xlink_uart_rx_deinit(&rx) == XLINK_OK);
}

typedef struct {
    uint8_t sent[32];
    size_t count;
    size_t chunk;
    bool disconnected;
} sender_t;

static xlink_status_t write_prefix(void* context, const uint8_t* data,
                                   size_t size, size_t* written) {
    sender_t* sender = context;
    if (sender->disconnected) {
        return XLINK_IO;
    }
    if (!sender->chunk) {
        return XLINK_BUSY;
    }
    *written = size < sender->chunk ? size : sender->chunk;
    CHECK(*written <= sizeof(sender->sent) - sender->count);
    memcpy(sender->sent + sender->count, data, *written);
    sender->count += *written;
    return XLINK_OK;
}

static void transmit_abort_before_delimiter(void) {
    uint8_t input[] = {7, 0xdb, 0};
    uint8_t storage[32], wire[32];
    size_t size;
    CHECK(xlink_uart_encode(input, sizeof(input), wire, sizeof(wire), &size) ==
          XLINK_OK);
    sender_t sender = {0};
    const xlink_uart_tx_config_t config = {
        storage, sizeof(storage), sizeof(input), write_prefix, &sender};
    xlink_uart_tx_t tx = {0};
    CHECK(xlink_uart_tx_init(&tx, &config) == XLINK_OK);
    xlink_record_t record = {input, sizeof(input), 2, 10};
    CHECK(xlink_uart_tx_submit(&tx, &record, 2) == XLINK_OK);
    input[0] = 1;
    CHECK(xlink_uart_tx_submit(&tx, &record, 3) == XLINK_BUSY &&
          xlink_uart_tx_step(&tx, 3) == XLINK_BUSY && sender.count == 0);
    sender.chunk = size - 1;
    CHECK(xlink_uart_tx_step(&tx, 4) == XLINK_OK && sender.count == size - 1 &&
          memcmp(sender.sent, wire, size - 1) == 0);
    CHECK(xlink_uart_tx_step(&tx, 10) == XLINK_TIMEOUT &&
          sender.count == size - 1 && xlink_uart_tx_pending(&tx));
    record.first_us = 10;
    record.deadline_us = 20;
    CHECK(xlink_uart_tx_submit(&tx, &record, 10) == XLINK_BUSY &&
          xlink_uart_tx_deinit(&tx) == XLINK_BUSY);
    sender.chunk = 1;
    CHECK(xlink_uart_tx_step(&tx, 11) == XLINK_OK &&
          xlink_uart_tx_pending(&tx) && sender.sent[size - 1] == 0xdb);
    CHECK(xlink_uart_tx_step(&tx, 11) == XLINK_OK &&
          !xlink_uart_tx_pending(&tx) && sender.sent[size] == 0xc0);
    CHECK(xlink_uart_tx_step(&tx, 11) == XLINK_NOT_FOUND);

    uint8_t receive[7];
    accepted_t received = {input, sizeof(input), 12, 32, 0, 0, false};
    const xlink_uart_rx_config_t receive_config = {
        receive, sizeof(receive), sizeof(input), 20, accept, &received};
    xlink_uart_rx_t rx = {0};
    CHECK(xlink_uart_rx_init(&rx, &receive_config) == XLINK_OK);
    size_t used;
    CHECK(xlink_uart_rx_feed(&rx, sender.sent, sender.count, 9, 11, &used) ==
              XLINK_CORRUPT &&
          used == sender.count && received.offers == 0);
    CHECK(xlink_uart_tx_submit(&tx, &record, 11) == XLINK_OK);
    size_t prefix = sender.count;
    sender.chunk = sizeof(sender.sent);
    CHECK(xlink_uart_tx_step(&tx, 11) == XLINK_OK &&
          !xlink_uart_tx_pending(&tx));
    CHECK(xlink_uart_rx_feed(&rx, sender.sent + prefix, sender.count - prefix,
                             12, 12, &used) == XLINK_OK &&
          used == sender.count - prefix && received.copies == 1);
    CHECK(xlink_uart_rx_deinit(&rx) == XLINK_OK &&
          xlink_uart_tx_deinit(&tx) == XLINK_OK);
}

static void abort_every_partial_prefix(void) {
    static const uint8_t packet[] = {0xdb, 0xc0, 0xdb, 0, 1, 0xc0};
    uint8_t wire[24];
    size_t length;
    CHECK(xlink_uart_encode(packet, sizeof(packet), wire, sizeof(wire),
                            &length) == XLINK_OK);
    for (size_t width = 1; width < length; ++width) {
        uint8_t tx_storage[sizeof(wire)], rx_storage[sizeof(packet) + 4];
        sender_t sender = {.chunk = width};
        accepted_t received = {packet, sizeof(packet), 10, 20, 0, 0, false};
        const xlink_uart_tx_config_t source = {tx_storage, sizeof(tx_storage),
                                               sizeof(packet), write_prefix,
                                               &sender};
        const xlink_uart_rx_config_t target = {
            rx_storage, sizeof(rx_storage), sizeof(packet), 10,
            accept,     &received};
        xlink_uart_tx_t tx = {0};
        xlink_uart_rx_t rx = {0};
        const xlink_record_t record = {packet, sizeof(packet), 1, 9};
        CHECK(xlink_uart_tx_init(&tx, &source) == XLINK_OK &&
              xlink_uart_rx_init(&rx, &target) == XLINK_OK);
        CHECK(xlink_uart_tx_submit(&tx, &record, 1) == XLINK_OK &&
              xlink_uart_tx_step(&tx, 1) == XLINK_OK && sender.count == width &&
              xlink_uart_tx_cancel(&tx) == XLINK_OK);
        while (xlink_uart_tx_pending(&tx)) {
            CHECK(xlink_uart_tx_step(&tx, 2) == XLINK_OK);
        }
        size_t position = 0, consumed;
        while (position < sender.count) {
            xlink_status_t result =
                xlink_uart_rx_feed(&rx, sender.sent + position,
                                   sender.count - position, 2, 2, &consumed);
            CHECK((result == XLINK_CORRUPT || result == XLINK_OK) && consumed &&
                  received.offers == 0);
            position += consumed;
        }
        CHECK(xlink_uart_rx_feed(&rx, wire, length, 10, 10, &consumed) ==
                  XLINK_OK &&
              consumed == length && received.copies == 1);
        CHECK(xlink_uart_tx_deinit(&tx) == XLINK_OK &&
              xlink_uart_rx_deinit(&rx) == XLINK_OK);
    }
}

static void discard_after_bilateral_isolation(void) {
    static const uint8_t data[] = {0, 0xc0, 0xdb};
    uint8_t pending_bytes[24], receive_bytes[sizeof(data) + 4];
    sender_t old_line = {.chunk = 2};
    accepted_t adoption = {data, sizeof(data), 7, 17, 0, 0, false};
    const xlink_uart_tx_config_t old_config = {
        pending_bytes, sizeof(pending_bytes), sizeof(data), write_prefix,
        &old_line};
    const xlink_uart_rx_config_t receiver = {
        receive_bytes, sizeof(receive_bytes), sizeof(data), 10, accept,
        &adoption};
    xlink_uart_tx_t tx = {0};
    xlink_uart_rx_t rx = {0};
    const xlink_record_t first = {data, sizeof(data), 1, 5};
    CHECK(xlink_uart_tx_init(&tx, &old_config) == XLINK_OK &&
          xlink_uart_rx_init(&rx, &receiver) == XLINK_OK &&
          xlink_uart_tx_submit(&tx, &first, 1) == XLINK_OK &&
          xlink_uart_tx_step(&tx, 1) == XLINK_OK && old_line.count == 2);
    size_t consumed;
    CHECK(xlink_uart_rx_feed(&rx, old_line.sent, old_line.count, 1, 2,
                             &consumed) == XLINK_OK &&
          consumed == old_line.count && adoption.offers == 0);

    old_line.disconnected = true;
    CHECK(xlink_uart_tx_step(&tx, 2) == XLINK_IO &&
          xlink_uart_tx_step(&tx, 3) == XLINK_IO &&
          xlink_uart_tx_deinit(&tx) == XLINK_BUSY);
    xlink_uart_isolation_t report = {.old_path_fenced = true};
    CHECK(xlink_uart_tx_discard(&tx, NULL) == XLINK_DENIED &&
          xlink_uart_tx_discard(&tx, &report) == XLINK_DENIED);
    report = (xlink_uart_isolation_t){.peer_rx_reset = true};
    CHECK(xlink_uart_tx_discard(&tx, &report) == XLINK_DENIED &&
          xlink_uart_tx_pending(&tx) &&
          xlink_uart_tx_submit(&tx, &first, 4) == XLINK_BUSY &&
          old_line.count == 2 && adoption.offers == 0);

    /* The old driver is now fenced, and the old peer parser is reset. */
    CHECK(xlink_uart_rx_deinit(&rx) == XLINK_OK);
    report.old_path_fenced = true;
    CHECK(xlink_uart_tx_discard(&tx, &report) == XLINK_OK &&
          !xlink_uart_tx_pending(&tx) &&
          xlink_uart_tx_submit(&tx, &first, 4) == XLINK_INVALID &&
          xlink_uart_tx_step(&tx, 4) == XLINK_INVALID && old_line.count == 2);

    sender_t new_line = {.chunk = sizeof(new_line.sent)};
    xlink_uart_tx_config_t new_config = old_config;
    new_config.context = &new_line;
    const xlink_record_t second = {data, sizeof(data), 6, 12};
    CHECK(xlink_uart_tx_init(&tx, &new_config) == XLINK_OK &&
          xlink_uart_rx_init(&rx, &receiver) == XLINK_OK &&
          xlink_uart_tx_submit(&tx, &second, 6) == XLINK_OK &&
          xlink_uart_tx_step(&tx, 6) == XLINK_OK &&
          xlink_uart_rx_feed(&rx, new_line.sent, new_line.count, 7, 7,
                             &consumed) == XLINK_OK &&
          consumed == new_line.count && adoption.copies == 1);
    CHECK(xlink_uart_tx_deinit(&tx) == XLINK_OK &&
          xlink_uart_rx_deinit(&rx) == XLINK_OK && old_line.count == 2);
}

int main(void) {
    receive_and_expire();
    corrupted_and_resync();
    transmit_abort_before_delimiter();
    abort_every_partial_prefix();
    discard_after_bilateral_isolation();
    return 0;
}
