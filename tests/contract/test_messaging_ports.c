/**
 * \file            test_messaging_ports.c
 * \brief           Check identity exhaustion and deferred local ownership
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/messaging/port.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_messaging_local_t* mailbox;
    unsigned calls;
} observer_t;

static xlink_status_t accept(void* ctx, const xlink_canonical_record_t* record,
                             uint64_t now_us) {
    observer_t* observer = ctx;
    if (record->payload_size != 1 || record->payload[0] != 42 ||
        xlink_messaging_local_step(observer->mailbox, now_us) != XLINK_BUSY ||
        xlink_messaging_local_send(observer->mailbox, record, 30) !=
            XLINK_BUSY) {
        return XLINK_CORRUPT;
    }
    return ++observer->calls == 1U ? XLINK_BUSY : XLINK_OK;
}

int main(void) {
    xlink_messaging_identity_t id = {.next_message_id = UINT64_MAX - 1U,
                                     .next_transaction_id = UINT64_MAX};
    uint64_t m = 12, t = 23;
    CHECK(xlink_messaging_claim(&id, &m, &m) == XLINK_INVALID && m == 12);
    CHECK(xlink_messaging_claim(&id, &m, &t) == XLINK_OK &&
          m == UINT64_MAX - 1U && t == UINT64_MAX);
    CHECK(xlink_messaging_claim(&id, &m, &t) == XLINK_EXHAUSTED &&
          m == UINT64_MAX - 1U && t == UINT64_MAX);
    CHECK(xlink_messaging_claim(&id, &m, NULL) == XLINK_OK && m == UINT64_MAX);
    CHECK(xlink_messaging_claim(&id, &m, NULL) == XLINK_EXHAUSTED &&
          m == UINT64_MAX);

    uint8_t queued = 0, source = 42;
    xlink_messaging_local_t mailbox = {
        .accept = accept, .payload = &queued, .capacity = 1};
    observer_t observer = {.mailbox = &mailbox};
    mailbox.context = &observer;
    xlink_canonical_record_t input = {
        .kind = XLINK_CANONICAL_SAMPLE, .payload = &source, .payload_size = 1};
    CHECK(xlink_messaging_local_step(&mailbox, 1) == XLINK_NOT_FOUND);
    CHECK(xlink_messaging_local_send(&mailbox, &input, 10) == XLINK_OK);
    source = 9;
    CHECK(observer.calls == 0U);
    CHECK(xlink_messaging_local_step(&mailbox, 3) == XLINK_BUSY);
    CHECK(xlink_messaging_local_send(&mailbox, &input, 10) == XLINK_BUSY);
    CHECK(xlink_messaging_local_step(&mailbox, 4) == XLINK_OK &&
          observer.calls == 2U);
    CHECK(xlink_messaging_local_send(&mailbox, &input, 5) == XLINK_OK);
    CHECK(xlink_messaging_local_step(&mailbox, 5) == XLINK_TIMEOUT &&
          observer.calls == 2U);
    return 0;
}
