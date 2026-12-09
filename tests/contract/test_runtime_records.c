/**
 * \file            test_runtime_records.c
 * \brief           Exercise record COPY, bounds and ingress evidence
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/runtime/records.h>

#define CHECK(e)                                                               \
    do {                                                                       \
        if (!(e)) {                                                            \
            fprintf(stderr, "%d: %s\n", __LINE__, #e);                         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_runtime_record_tx_t tx;
    const xlink_canonical_record_t* sample;
    uint8_t bytes[90];
    xlink_record_t copy;
    xlink_status_t nested;
    uint64_t now;
    bool blocked;
} fixture_t;

static uint64_t now(void* context) {
    return ((fixture_t*)context)->now;
}

static xlink_status_t copy(void* context, const xlink_record_t* r,
                           uint64_t clock) {
    fixture_t* f = context;
    if (f->blocked) {
        return XLINK_BUSY;
    }
    if (clock != f->now || r->size > sizeof(f->bytes)) {
        return XLINK_INVALID;
    }
    f->nested = xlink_runtime_record_send(&f->tx, f->sample, 40);
    memcpy(f->bytes, r->data, r->size);
    f->copy = *r;
    f->copy.data = f->bytes;
    return XLINK_OK;
}

static xlink_status_t expired(void* ctx, const xlink_canonical_record_t* r,
                              uint64_t first, uint64_t current, uint64_t* due) {
    (void)ctx;
    (void)first;
    *due = current;
    return r->source == 1 ? XLINK_OK : XLINK_DENIED;
}

static xlink_status_t slow_check(void* context,
                                 const xlink_canonical_record_t* record,
                                 uint64_t observed, uint64_t current,
                                 uint64_t* due) {
    (void)record;
    (void)observed;
    (void)current;
    (void)due;
    fixture_t* f = context;
    f->now = f->copy.deadline_us;
    return XLINK_OK;
}

int main(void) {
    fixture_t f = {.now = 10};
    uint8_t scratch[90], payload = 22;
    const xlink_canonical_record_t sample = {
        .source_generation = 1,
        .target_generation = 6,
        .domain = 1,
        .source = 1,
        .source_endpoint = 1,
        .destination = 2,
        .destination_endpoint = 1,
        .kind = XLINK_CANONICAL_SAMPLE,
        .payload = &payload,
        .payload_size = 1,
    };
    f.sample = &sample;
    f.tx = (xlink_runtime_record_tx_t){.now = now,
                                       .clock_context = &f,
                                       .submit = copy,
                                       .context = &f,
                                       .scratch = scratch,
                                       .capacity = sizeof(scratch),
                                       .residence_us = 12};
    CHECK(xlink_runtime_record_send(&f.tx, &sample, 10) == XLINK_TIMEOUT);
    f.blocked = true;
    CHECK(xlink_runtime_record_send(&f.tx, &sample, 40) == XLINK_BUSY &&
          !f.copy.size);
    f.blocked = false;
    CHECK(xlink_runtime_record_send(&f.tx, &sample, 25) == XLINK_OK);
    CHECK(f.nested == XLINK_BUSY && f.copy.first_us == 10 &&
          f.copy.deadline_us == 22);
    memset(scratch, 0, sizeof(scratch));
    payload = 0;
    xlink_canonical_record_t decoded;
    CHECK(xlink_canonical_decode(f.copy.data, f.copy.size, &decoded) ==
          XLINK_OK);
    CHECK(decoded.payload[0] == 22);
    xlink_t receiver = {0};
    xlink_runtime_record_rx_t rx = {
        .runtime = &receiver, .now = now, .clock_context = &f};
    CHECK(xlink_runtime_record_accept(&rx, &f.copy) == XLINK_INVALID);
    rx.authorize = expired;
    f.now = 12;
    f.bytes[f.copy.size - 1] ^= 1;
    CHECK(xlink_runtime_record_accept(&rx, &f.copy) == XLINK_CORRUPT);
    f.bytes[f.copy.size - 1] ^= 1;
    CHECK(xlink_runtime_record_accept(&rx, &f.copy) == XLINK_TIMEOUT);
    rx.authorize = slow_check;
    rx.context = &f;
    CHECK(xlink_runtime_record_accept(&rx, &f.copy) == XLINK_TIMEOUT);
    return 0;
}
