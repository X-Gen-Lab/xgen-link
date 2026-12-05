/**
 * \file            can_stream.c
 * \brief           Transfer two credited blocks and replay a lost FIN_ACK
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "can_link.h"

#include <stdio.h>
#include <string.h>
#include <xlink/messaging/stream.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_stream_t stream;
    uint8_t bytes[4];
    unsigned writes;
    unsigned commits;
    bool dropped_finish;
} receiver_t;

static xlink_status_t write_block(void* context, uint32_t offset,
                                  const uint8_t* data, uint16_t size) {
    receiver_t* receiver = context;
    if (offset > sizeof(receiver->bytes) ||
        size > sizeof(receiver->bytes) - offset) {
        return XLINK_INVALID;
    }
    memcpy(receiver->bytes + offset, data, size);
    ++receiver->writes;
    return XLINK_OK;
}

static xlink_status_t commit(void* context, uint32_t total) {
    receiver_t* receiver = context;
    if (total != sizeof(receiver->bytes) ||
        memcmp(receiver->bytes, "data", total)) {
        return XLINK_CORRUPT;
    }
    ++receiver->commits;
    return XLINK_OK;
}

static xlink_status_t ingress(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t now_us) {
    receiver_t* receiver = context;
    if (record->code == XLINK_CANONICAL_STREAM_FIN_ACK &&
        !receiver->dropped_finish) {
        receiver->dropped_finish = true;
        return XLINK_OK;
    }
    return xlink_stream_accept(&receiver->stream, record, now_us);
}

int main(void) {
    uint64_t now = 10;
    receiver_t peer[2] = {0};
    demo_link_t links[2] = {0};
    xlink_messaging_identity_t identities[2] = {0};
    uint8_t blocks[2][2];
    const xlink_stream_receive_t storage = {.write = write_block,
                                            .finish = commit};
    xlink_stream_config_t config[2];
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(demo_can_init(&links[i], 0x120U + i * 0x10U, &now,
                            XLINK_TRANSPORT_SEGMENT_FD, ingress,
                            &peer[1U - i]) == XLINK_OK);
        config[i] =
            (xlink_stream_config_t){.identity = &identities[i],
                                    .send = xlink_messaging_can_send,
                                    .send_context = &links[i].send,
                                    .buffer = blocks[i],
                                    .local = {.generation = 2U + i,
                                              .node = (uint16_t)(1U + i),
                                              .endpoint = 10},
                                    .remote = {.generation = 3U - i,
                                               .node = (uint16_t)(2U - i),
                                               .endpoint = 10},
                                    .stream_id = 0,
                                    .total = 4,
                                    .window = 2,
                                    .initial_credit = 2,
                                    .retry_us = 10,
                                    .idle_us = 100,
                                    .residence_us = 40,
                                    .history_us = 140,
                                    .max_block = 2,
                                    .domain = 1,
                                    .traffic_class = 3,
                                    .max_attempts = 4};
        if (i == 1U) {
            config[i].receive = &storage;
            config[i].receive_context = &peer[i];
        }
        CHECK(xlink_stream_init(&peer[i].stream, &config[i]) == XLINK_OK);
    }
    CHECK(xlink_stream_open(&peer[0].stream, now) == XLINK_OK);
    xlink_stream_progress_t sender, receiver;
    bool wrote_first = false, wrote_second = false;
    for (; now < 80; ++now) {
        CHECK(xlink_stream_progress(&peer[0].stream, &sender) == XLINK_OK);
        CHECK(xlink_stream_progress(&peer[1].stream, &receiver) == XLINK_OK);
        if (sender.phase == XLINK_STREAM_FINISHED) {
            break;
        }
        if (receiver.phase == XLINK_STREAM_ACTIVE && receiver.next == 2 &&
            receiver.limit == 2) {
            CHECK(xlink_stream_grant(&peer[1].stream, 4, now) == XLINK_OK);
        }
        if (sender.phase == XLINK_STREAM_ACTIVE) {
            if (!wrote_first) {
                CHECK(xlink_stream_write(&peer[0].stream, (const uint8_t*)"da",
                                         2, now) == XLINK_OK);
                wrote_first = true;
            } else if (!wrote_second && sender.next == 2 && sender.limit == 4) {
                CHECK(xlink_stream_write(&peer[0].stream, (const uint8_t*)"ta",
                                         2, now) == XLINK_OK);
                wrote_second = true;
            } else if (sender.next == 4) {
                CHECK(xlink_stream_finish(&peer[0].stream, now) == XLINK_OK);
            }
        }
        for (unsigned i = 0; i < 2; ++i) {
            xlink_status_t status = xlink_stream_step(&peer[i].stream, now);
            CHECK(status == XLINK_OK || status == XLINK_NOT_FOUND);
            CHECK(demo_can_step(&links[i]) == XLINK_OK);
        }
    }
    CHECK(sender.phase == XLINK_STREAM_FINISHED &&
          receiver.phase == XLINK_STREAM_FINISHED &&
          sender.outcome == XLINK_OK);
    CHECK(peer[0].dropped_finish && peer[1].writes == 2U &&
          peer[1].commits == 1U && sender.next == 4U);
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(xlink_stream_deinit(&peer[i].stream, now + 200U) == XLINK_OK);
        CHECK(demo_can_close(&links[i]) == XLINK_OK);
    }
    puts("stream bytes=4 writes=2 commits=1 recovered_finish=1");
    return 0;
}
