/**
 * \file            test_udp.c
 * \brief           Datagram size limits, staging and COPY admission
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/udp/udp.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

typedef struct {
    uint8_t bytes[8];
    uint16_t length;
    xlink_status_t receive;
    xlink_status_t send;
    uint64_t first;
    uint64_t deadline;
    bool busy;
    unsigned offered;
    unsigned sent;
    unsigned read;
} fixture_t;

static xlink_status_t read_datagram(void* context, uint8_t* data,
                                    uint16_t capacity, uint16_t* size) {
    fixture_t* f = context;
    ++f->read;
    if (f->receive != XLINK_OK) {
        return f->receive;
    }
    if (f->length <= capacity) {
        memcpy(data, f->bytes, f->length);
    }
    *size = f->length;
    return XLINK_OK;
}

static xlink_status_t send_datagram(void* context, const uint8_t* data,
                                    uint16_t size) {
    fixture_t* f = context;
    CHECK(size == f->length && memcmp(f->bytes, data, size) == 0);
    ++f->sent;
    return f->send;
}

static xlink_status_t accept(void* context, const xlink_record_t* record) {
    fixture_t* f = context;
    CHECK(record->size == f->length && record->first_us == f->first &&
          record->deadline_us == f->deadline &&
          memcmp(f->bytes, record->data, record->size) == 0);
    ++f->offered;
    return f->busy ? XLINK_BUSY : XLINK_OK;
}

int main(void) {
    fixture_t bus = {.bytes = {1, 0, 0xff, 9}, .length = 4, .send = XLINK_BUSY};
    uint8_t store[4];
    const xlink_udp_config_t cfg = {store, sizeof(store), 4,
                                    5,     read_datagram, send_datagram,
                                    &bus,  accept,        &bus};
    xlink_udp_t udp = {0};
    CHECK(xlink_udp_init(&udp, &cfg) == XLINK_OK);
    CHECK(xlink_udp_init(&udp, &cfg) == XLINK_BUSY);
    xlink_record_t record = {bus.bytes, 4, 10, 15};
    CHECK(xlink_udp_submit(&udp, &record, 9) == XLINK_INVALID && bus.sent == 0);
    CHECK(xlink_udp_submit(&udp, &record, 10) == XLINK_BUSY && bus.sent == 1);
    bus.send = XLINK_OK;
    CHECK(xlink_udp_submit(&udp, &record, 11) == XLINK_OK && bus.sent == 2);
    record.size = 5;
    CHECK(xlink_udp_submit(&udp, &record, 11) == XLINK_NO_SPACE &&
          bus.sent == 2);
    record.size = 4;
    CHECK(xlink_udp_submit(&udp, &record, 15) == XLINK_TIMEOUT &&
          bus.sent == 2);

    bus.first = 15;
    bus.deadline = 20;
    bus.busy = true;
    CHECK(xlink_udp_rx_step(&udp, 15) == XLINK_BUSY && bus.read == 1 &&
          bus.offered == 1);
    CHECK(xlink_udp_rx_step(&udp, 16) == XLINK_BUSY && bus.read == 1 &&
          bus.offered == 2);
    CHECK(xlink_udp_rx_step(&udp, 20) == XLINK_TIMEOUT && bus.read == 1 &&
          bus.offered == 2);
    CHECK(xlink_udp_rx_step(&udp, 19) == XLINK_INVALID && bus.read == 1);
    bus.length = 0;
    CHECK(xlink_udp_rx_step(&udp, 20) == XLINK_CORRUPT && bus.offered == 2);
    bus.length = 5;
    CHECK(xlink_udp_rx_step(&udp, 20) == XLINK_NO_SPACE && bus.offered == 2);
    bus.length = 4;
    bus.first = 21;
    bus.deadline = 26;
    bus.busy = false;
    CHECK(xlink_udp_rx_step(&udp, 21) == XLINK_OK && bus.read == 4 &&
          bus.offered == 3);
    bus.receive = XLINK_BUSY;
    CHECK(xlink_udp_rx_step(&udp, 21) == XLINK_BUSY && bus.read == 5 &&
          bus.offered == 3);
    CHECK(xlink_udp_deinit(&udp) == XLINK_OK);
    return 0;
}
