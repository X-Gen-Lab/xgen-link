/**
 * \file            test_stream.c
 * \brief           Stop-and-wait stream behavior under loss and backpressure
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/messaging/stream.h>

#include <stdio.h>
#include <string.h>

#define CHECK(e)                                                               \
    do {                                                                       \
        if (!(e)) {                                                            \
            fprintf(stderr, "%d: %s\n", __LINE__, #e);                         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_canonical_record_t record;
    uint8_t bytes[4];
    uint64_t deadline;
    unsigned sends;
    bool busy;
} mailbox_t;

typedef struct {
    uint8_t bytes[8];
    uint32_t accepted;
    unsigned writes;
    unsigned commits;
    bool busy;
} sink_t;

static xlink_status_t send(void* ctx, const xlink_canonical_record_t* record,
                           uint64_t deadline_us) {
    mailbox_t* m = ctx;
    if (!deadline_us || record->payload_size > sizeof(m->bytes)) {
        return XLINK_INVALID;
    }
    if (m->busy) {
        return XLINK_BUSY;
    }
    m->record = *record;
    m->deadline = deadline_us;
    if (record->payload_size) {
        memcpy(m->bytes, record->payload, record->payload_size);
        m->record.payload = m->bytes;
    }
    ++m->sends;
    return XLINK_OK;
}

static xlink_status_t store(void* ctx, uint32_t offset, const uint8_t* bytes,
                            uint16_t size) {
    sink_t* sink = ctx;
    if (sink->busy) {
        return XLINK_BUSY;
    }
    if (offset != sink->accepted || size > sizeof(sink->bytes) - offset) {
        return XLINK_IO;
    }
    memcpy(sink->bytes + offset, bytes, size);
    sink->accepted += size;
    ++sink->writes;
    return XLINK_OK;
}

static xlink_status_t commit(void* ctx, uint32_t total) {
    sink_t* sink = ctx;
    if (sink->busy) {
        return XLINK_BUSY;
    }
    if (total != sink->accepted) {
        return XLINK_IO;
    }
    ++sink->commits;
    return XLINK_OK;
}

static const xlink_stream_receive_t operations = {.write = store,
                                                  .finish = commit};

static int fault_trace(void) {
    xlink_stream_t sender = {0}, receiver = {0};
    xlink_messaging_identity_t sending = {0}, receiving = {0};
    mailbox_t outbound = {0}, inbound = {0};
    uint8_t tx_buf[4], rx_buf[4];
    sink_t sink = {0};
    xlink_stream_config_t tx = {
        .identity = &sending,
        .send = send,
        .send_context = &outbound,
        .buffer = tx_buf,
        .local = {.generation = 7, .node = 1, .endpoint = 2},
        .remote = {.generation = 9, .node = 3, .endpoint = 4},
        .stream_id = 0,
        .total = 6,
        .window = 4,
        .initial_credit = 4,
        .retry_us = 10,
        .idle_us = 100,
        .residence_us = 5,
        .history_us = 105,
        .max_block = 4,
        .domain = 1,
        .traffic_class = 2,
        .max_attempts = 2,
    };
    xlink_stream_config_t rx = tx;
    rx.identity = &receiving;
    rx.local = tx.remote;
    rx.remote = tx.local;
    rx.receive = &operations;
    rx.receive_context = &sink;
    rx.send_context = &inbound;
    rx.buffer = rx_buf;
    CHECK(xlink_stream_init(&sender, &tx) == XLINK_OK);
    CHECK(xlink_stream_init(&receiver, &rx) == XLINK_OK);
    CHECK(xlink_stream_open(&sender, 1) == XLINK_OK);
    outbound.busy = true;
    CHECK(xlink_stream_step(&sender, 1) == XLINK_BUSY);
    uint64_t wake;
    CHECK(xlink_stream_next(&sender, 2, &wake) && wake == 11);
    CHECK(xlink_stream_step(&sender, 2) == XLINK_NOT_FOUND);
    outbound.busy = false;
    CHECK(xlink_stream_step(&sender, 11) == XLINK_OK && outbound.sends == 1);
    CHECK(outbound.deadline == 16);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 12) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 12) == XLINK_OK);
    CHECK(inbound.deadline == 17);
    CHECK(inbound.record.identity.stream.limit == 4);
    xlink_canonical_record_t stale = inbound.record;
    stale.target_generation = 6;
    CHECK(xlink_stream_accept(&sender, &stale, 13) == XLINK_DENIED);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 13) == XLINK_OK);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 13) == XLINK_OK);
    uint8_t first[] = {1, 2};
    static const uint8_t second[] = {3, 4, 5, 6};
    CHECK(xlink_stream_write(&sender, first, sizeof(first), 14) == XLINK_OK);
    first[0] = 99;
    CHECK(xlink_stream_write(&sender, second, 1, 14) == XLINK_BUSY);
    CHECK(xlink_stream_step(&sender, 14) == XLINK_OK);
    uint64_t data_id = outbound.record.identity.stream.message_id;
    CHECK(outbound.record.payload[0] == 1);
    sink.busy = true;
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 15) == XLINK_BUSY);
    CHECK(sink.accepted == 0 && sink.writes == 0);
    sink.busy = false;
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 16) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 16) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 24) == XLINK_OK);
    CHECK(outbound.record.identity.stream.message_id == data_id);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 25) == XLINK_OK);
    CHECK(sink.accepted == 2 && sink.writes == 1 && sink.bytes[0] == 1);
    xlink_canonical_record_t altered = outbound.record;
    static const uint8_t conflict[] = {1, 9};
    altered.payload = conflict;
    CHECK(xlink_stream_accept(&receiver, &altered, 25) == XLINK_CORRUPT);
    CHECK(xlink_stream_step(&receiver, 25) == XLINK_OK);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 26) == XLINK_OK);
    CHECK(xlink_stream_write(&sender, second, sizeof(second), 27) ==
          XLINK_BUSY);
    CHECK(xlink_stream_grant(&receiver, 7, 27) == XLINK_DENIED);
    CHECK(xlink_stream_grant(&receiver, 6, 27) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 27) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 27) == XLINK_OK);
    CHECK(outbound.record.code == XLINK_CANONICAL_STREAM_PROBE);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 28) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 28) == XLINK_OK);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 29) == XLINK_OK);
    CHECK(xlink_stream_accept(&sender, &stale, 29) == XLINK_DENIED);
    CHECK(xlink_stream_write(&sender, second, sizeof(second), 30) == XLINK_OK);
    CHECK(xlink_stream_finish(&sender, 30) == XLINK_BUSY);
    CHECK(xlink_stream_step(&sender, 30) == XLINK_OK);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 31) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 31) == XLINK_OK);
    xlink_canonical_record_t bad = inbound.record;
    bad.identity.stream.offset = 5;
    CHECK(xlink_stream_accept(&sender, &bad, 32) == XLINK_DENIED);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 32) == XLINK_OK);
    CHECK(xlink_stream_finish(&sender, 33) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 33) == XLINK_OK);
    receiving.next_message_id = UINT64_MAX;
    sink.busy = true;
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 34) == XLINK_BUSY);
    CHECK(receiving.message_exhausted && sink.commits == 0);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 34) == XLINK_BUSY);
    sink.busy = false;
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 34) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 34) == XLINK_OK);
    uint64_t fin_ack_id = inbound.record.identity.stream.message_id;
    CHECK(xlink_stream_step(&sender, 43) == XLINK_OK);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 44) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 44) == XLINK_OK);
    CHECK(inbound.record.identity.stream.message_id == fin_ack_id);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 45) == XLINK_OK);
    CHECK(sink.accepted == 6 && sink.commits == 1 && sink.writes == 2);
    xlink_stream_progress_t mark;
    CHECK(xlink_stream_progress(&sender, &mark) == XLINK_OK);
    CHECK(mark.next == 6 && mark.phase == XLINK_STREAM_FINISHED &&
          mark.outcome == XLINK_OK);
    CHECK(xlink_stream_deinit(&receiver, 139) == XLINK_BUSY);
    CHECK(xlink_stream_deinit(&receiver, 140) == XLINK_OK);
    CHECK(xlink_stream_deinit(&sender, 150) == XLINK_BUSY);
    CHECK(xlink_stream_deinit(&sender, 151) == XLINK_OK);

    /* Product recovery rolls back uncommitted bytes and binds fresh nodes. */
    xlink_canonical_record_t old_fin = outbound.record;
    tx.local.generation = rx.remote.generation = 8;
    tx.remote.generation = rx.local.generation = 10;
    sending = receiving = (xlink_messaging_identity_t){0};
    tx.resume_offset = rx.resume_offset = sink.accepted = 2;
    CHECK(xlink_stream_init(&sender, &tx) == XLINK_OK);
    CHECK(xlink_stream_init(&receiver, &rx) == XLINK_OK);
    CHECK(xlink_stream_accept(&receiver, &old_fin, 152) == XLINK_DENIED);
    CHECK(xlink_stream_open(&sender, 153) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 153) == XLINK_OK);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 154) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 154) == XLINK_OK);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 155) == XLINK_OK);
    CHECK(xlink_stream_progress(&sender, &mark) == XLINK_OK && mark.next == 2);
    CHECK(xlink_stream_cancel(&sender, 156) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 156) == XLINK_OK);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 157) == XLINK_OK);
    CHECK(xlink_stream_progress(&receiver, &mark) == XLINK_OK &&
          mark.phase == XLINK_STREAM_STOPPED &&
          mark.outcome == XLINK_CANCELLED);
    CHECK(xlink_stream_write(&sender, second, 1, 157) == XLINK_CANCELLED);

    CHECK(xlink_stream_deinit(&sender, 263) == XLINK_OK);
    CHECK(xlink_stream_deinit(&receiver, 263) == XLINK_OK);
    tx.stream_id = rx.stream_id = 1;
    CHECK(xlink_stream_init(&sender, &tx) == XLINK_OK);
    CHECK(xlink_stream_init(&receiver, &rx) == XLINK_OK);
    CHECK(xlink_stream_open(&sender, 264) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 264) == XLINK_OK);
    CHECK(xlink_stream_accept(&receiver, &outbound.record, 265) == XLINK_OK);
    CHECK(xlink_stream_step(&receiver, 265) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, 274) == XLINK_OK);
    CHECK(xlink_stream_accept(&sender, &inbound.record, 284) == XLINK_DENIED);
    CHECK(xlink_stream_progress(&sender, &mark) == XLINK_OK);
    CHECK(mark.phase == XLINK_STREAM_STOPPED && mark.outcome == XLINK_TIMEOUT);

    CHECK(xlink_stream_deinit(&sender, 390) == XLINK_OK);
    tx.stream_id = 2;
    CHECK(xlink_stream_init(&sender, &tx) == XLINK_OK);
    CHECK(xlink_stream_open(&sender, UINT64_MAX - 107U) == XLINK_OK);
    CHECK(xlink_stream_step(&sender, UINT64_MAX - 107U) == XLINK_OK);
    CHECK(outbound.deadline == UINT64_MAX - 106U);
    CHECK(xlink_stream_step(&sender, UINT64_MAX) == XLINK_TIMEOUT);
    CHECK(xlink_stream_deinit(&sender, UINT64_MAX) == XLINK_OK);
    return 0;
}

int main(void) {
    return fault_trace();
}
