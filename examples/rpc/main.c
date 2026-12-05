/**
 * \file            main.c
 * \brief           Retry one request after losing its first response
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifdef XLINK_DEMO_SOCKETCAN
#define _POSIX_C_SOURCE 200809L
#include "can_raw.h"
#endif

#include <stdio.h>
#include <xlink/messaging/delivery.h>

#ifdef XLINK_DEMO_CAN
#include "can_link.h"
#endif

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_delivery_t engine;
    xlink_delivery_token_t request;
    unsigned calls;
    unsigned completions;
    uint8_t result;
    bool event;
    bool dropped_reply;
    bool work_pending;
} node_t;

static xlink_status_t execute(void* context, xlink_delivery_token_t request,
                              const uint8_t* payload, uint16_t size) {
    node_t* node = context;
    if (size != 1U || payload[0] != 41U) {
        return XLINK_DENIED;
    }
    ++node->calls;
    node->request = request;
    node->work_pending = !node->event;
    return XLINK_OK;
}

static void completed(void* context, xlink_delivery_token_t token,
                      xlink_status_t status, uint8_t code, const uint8_t* data,
                      uint16_t size) {
    node_t* node = context;
    ++node->completions;
    if (token.id || status != XLINK_OK) {
        return;
    }
    if (node->event && code == XLINK_CANONICAL_DELIVERED && !size) {
        node->result = code;
    } else if (!node->event && !code && size == 1U) {
        node->result = data[0];
    }
}

static xlink_status_t receive_record(void* context,
                                     const xlink_canonical_record_t* record,
                                     uint64_t now_us) {
    node_t* node = context;
    if ((record->kind == XLINK_CANONICAL_RESPONSE ||
         record->kind == XLINK_CANONICAL_ACK) &&
        !node->dropped_reply) {
        node->dropped_reply = true;
        return XLINK_OK;
    }
    return xlink_delivery_ingress(&node->engine, record, now_us);
}

int main(int argc, char* argv[]) {
    bool event = argc >= 2 && argv[1][0] == 'e';
    uint8_t stage = event ? XLINK_CANONICAL_DELIVERED : 0;
    uint8_t kind = event ? XLINK_CANONICAL_EVENT : XLINK_CANONICAL_REQUEST;
    node_t nodes[] = {{.event = event}, {.event = event}};
    xlink_messaging_identity_t identities[2] = {0};
    xlink_delivery_peer_t peers[] = {{.generation = 9, .node = 2},
                                     {.generation = 7, .node = 1}};
    const xlink_delivery_binding_t bindings[] = {{.context = &nodes[0],
                                                  .complete = completed,
                                                  .local_endpoint = 10,
                                                  .peer_endpoint = 11,
                                                  .max_request = 1,
                                                  .max_response = event ? 0 : 1,
                                                  .kind = kind,
                                                  .ack_stage = stage,
                                                  .traffic_class = 2,
                                                  .feedback_class = 2},
                                                 {.context = &nodes[1],
                                                  .receive = execute,
                                                  .local_endpoint = 11,
                                                  .peer_endpoint = 10,
                                                  .max_request = 1,
                                                  .max_response = event ? 0 : 1,
                                                  .kind = kind,
                                                  .ack_stage = stage,
                                                  .traffic_class = 2,
                                                  .feedback_class = 2,
                                                  .incoming = true}};
    uint8_t sent, request, reply;
    xlink_delivery_pending_t pending = {.bytes = &sent, .capacity = 1};
    xlink_delivery_history_t history = {.request = &request,
                                        .response = &reply,
                                        .request_capacity = 1,
                                        .response_capacity = 1};
    uint64_t now = 10;
#ifdef XLINK_DEMO_CAN
    uint8_t mode = argc >= 2 && (event || argv[1][0] == 'f')
                       ? XLINK_TRANSPORT_SEGMENT_FD
                       : XLINK_TRANSPORT_SEGMENT_CLASSIC;
    demo_link_t links[2] = {0};
    xlink_messaging_send_fn send = xlink_messaging_can_send;
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(demo_can_init(&links[i], 0x100U + i * 0x10U, &now, mode,
                            receive_record, &nodes[1U - i]) == XLINK_OK);
    }
#ifdef XLINK_DEMO_SOCKETCAN
    int sockets[2] = {-1, -1};
    if (argc == 3) {
        for (unsigned i = 0; i < 2; ++i) {
            sockets[i] = test_open_can(argv[2]);
            CHECK(sockets[i] >= 0);
        }
        for (unsigned i = 0; i < 2; ++i) {
            links[i].source_fd = sockets[i];
            links[i].target_fd = sockets[1U - i];
        }
    }
#endif
#else
    uint8_t bytes[2];
    xlink_messaging_local_t links[] = {{.accept = receive_record,
                                        .context = &nodes[1],
                                        .payload = &bytes[0],
                                        .capacity = 1},
                                       {.accept = receive_record,
                                        .context = &nodes[0],
                                        .payload = &bytes[1],
                                        .capacity = 1}};
    xlink_messaging_send_fn send = xlink_messaging_local_send;
#endif

    xlink_delivery_config_t config[2];
    for (unsigned i = 0; i < 2; ++i) {
        config[i] =
            (xlink_delivery_config_t){.generation = peers[1U - i].generation,
                                      .identity = &identities[i],
                                      .peers = &peers[i],
                                      .bindings = &bindings[i],
                                      .send = send,
#ifdef XLINK_DEMO_CAN
                                      .send_context = &links[i].send,
#else
                                      .send_context = &links[i],
#endif
                                      .retry_us = 10,
                                      .retry_span_us = 60,
                                      .residence_us = 40,
                                      .result_hold_us = 50,
                                      .domain = 1,
                                      .node = (uint16_t)(i + 1U),
                                      .peer_count = 1,
                                      .binding_count = 1,
                                      .max_attempts = 4};
        if (i == 0U) {
            config[i].pending = &pending;
            config[i].pending_count = 1;
        } else {
            config[i].history = &history;
            config[i].history_count = 1;
        }
        CHECK(xlink_delivery_init(&nodes[i].engine, &config[i], now) ==
              XLINK_OK);
    }
    uint8_t command = 41;
    xlink_delivery_token_t token;
    CHECK(xlink_delivery_submit(&nodes[0].engine, 0, &command, 1, 70, now,
                                &token) == XLINK_OK);
    command = 0;
    for (; now < 65 && !nodes[0].completions; ++now) {
        for (unsigned i = 0; i < 2; ++i) {
            size_t worked;
            CHECK(xlink_delivery_step(&nodes[i].engine, now, 4, &worked) ==
                  XLINK_OK);
#ifdef XLINK_DEMO_CAN
            CHECK(demo_can_step(&links[i]) == XLINK_OK);
#else
            xlink_status_t status = xlink_messaging_local_step(&links[i], now);
            CHECK(status == XLINK_OK || status == XLINK_NOT_FOUND ||
                  status == XLINK_DUPLICATE);
#endif
        }
        if (nodes[1].work_pending) {
            nodes[1].work_pending = false;
            uint8_t result = 42;
            CHECK(xlink_delivery_resolve(&nodes[1].engine, nodes[1].request, 0,
                                         &result, 1, now) == XLINK_OK);
        }
    }
    CHECK(nodes[1].calls == 1 && nodes[0].completions == 1 &&
          nodes[0].dropped_reply &&
          nodes[0].result == (event ? XLINK_CANONICAL_DELIVERED : 42));
    for (unsigned i = 0; i < 2; ++i) {
#ifdef XLINK_DEMO_CAN
        CHECK(links[i].frames > 0 && demo_can_close(&links[i]) == XLINK_OK);
#endif
        CHECK(xlink_delivery_close(&nodes[i].engine, now) == XLINK_OK);
    }
#ifdef XLINK_DEMO_SOCKETCAN
    if (sockets[0] >= 0) {
        CHECK(close(sockets[0]) == 0 && close(sockets[1]) == 0);
    }
#endif
    if (event) {
        puts("event calls=1 completions=1 delivered=1 recovered_ack=1");
    } else {
        printf("rpc calls=%u completions=%u result=%u recovered_reply=1\n",
               nodes[1].calls, nodes[0].completions, nodes[0].result);
    }
    return 0;
}
