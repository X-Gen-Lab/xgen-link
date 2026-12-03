/**
 * \file            main.c
 * \brief           Replay a lost RPC result across two CAN routers
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifdef XLINK_DEMO_SOCKETCAN
#define _POSIX_C_SOURCE 200809L
#include "can_raw.h"
#endif

#include "../reliable_rpc/can_link.h"

#include <stdio.h>
#include <string.h>
#include <xlink/messaging/delivery.h>
#include <xlink/network/can.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { ENVELOPE = 96, CLIENT = 1, SERVER = 2 };

typedef struct {
    xlink_delivery_t delivery;
    xlink_delivery_token_t work;
    unsigned executions;
    unsigned completions;
    bool lost_reply;
    bool pending;
    uint8_t result;
} endpoint_t;

typedef struct {
    xlink_router_t router;
    xlink_router_link_state_t state[2];
    xlink_router_slot_t slots[2];
    xlink_router_config_t config;
    xlink_network_can_ingress_t inputs[2];
    xlink_network_can_rx_t receiver;
    xlink_network_can_path_t paths[2];
    xlink_network_can_tx_t sender;
    uint8_t data[2][ENVELOPE];
    uint8_t retry_bytes[ENVELOPE];
    uint16_t retry_size;
    uint8_t expected_hops;
    unsigned forwarded;
    bool busy_once;
    bool retried;
} relay_t;

static uint64_t clock_us(void* context) {
    return *(const uint64_t*)context;
}

static xlink_status_t serve(void* context, xlink_delivery_token_t token,
                            const uint8_t* payload, uint16_t size) {
    endpoint_t* node = context;
    if (size != 1 || payload[0] != 41 || node->pending) {
        return XLINK_DENIED;
    }
    ++node->executions;
    node->work = token;
    node->pending = true;
    return XLINK_OK;
}

static void complete(void* context, xlink_delivery_token_t token,
                     xlink_status_t status, uint8_t code, const uint8_t* bytes,
                     uint16_t size) {
    endpoint_t* node = context;
    ++node->completions;
    if (token.id == 0 && status == XLINK_OK && code == 0 && size == 1) {
        node->result = bytes[0];
    }
}

static xlink_status_t endpoint_input(void* context,
                                     const xlink_canonical_record_t* record,
                                     uint64_t now_us) {
    endpoint_t* node = context;
    if (record->remaining_hops != 0) {
        return XLINK_CORRUPT;
    }
    if (record->kind == XLINK_CANONICAL_RESPONSE && !node->lost_reply) {
        node->lost_reply = true;
        return XLINK_OK;
    }
    return xlink_delivery_ingress(&node->delivery, record, now_us);
}

static xlink_status_t checked_send(void* context,
                                   const xlink_router_link_t* output,
                                   uint64_t generation, const uint8_t* data,
                                   uint16_t size, uint64_t deadline_us) {
    relay_t* relay = context;
    uint8_t expected = data[1] == XLINK_CANONICAL_REQUEST
                           ? relay->expected_hops
                           : (uint8_t)(1U - relay->expected_hops);
    if (data[0] != expected || size > ENVELOPE) {
        return XLINK_CORRUPT;
    }
    if (relay->busy_once && !relay->retry_size) {
        relay->retry_size = size;
        memcpy(relay->retry_bytes, data, size);
        return XLINK_BUSY;
    }
    if (relay->busy_once && !relay->retried) {
        if (size != relay->retry_size ||
            memcmp(relay->retry_bytes, data, size)) {
            return XLINK_CORRUPT;
        }
        relay->retried = true;
    }
    xlink_status_t status = xlink_network_can_send(
        &relay->sender, output, generation, data, size, deadline_us);
    if (status == XLINK_OK) {
        ++relay->forwarded;
    }
    return status;
}

static xlink_network_can_path_t path(demo_link_t* link, uint64_t* now,
                                     uint16_t iface, uint16_t peer) {
    return (xlink_network_can_path_t){.tx = &link->tx,
                                      .now = clock_us,
                                      .clock_context = now,
                                      .residence_us = 40,
                                      .interface_id = iface,
                                      .peer = peer};
}

static xlink_status_t relay_init(relay_t* relay,
                                 const xlink_router_link_t* neighbors,
                                 const xlink_router_flow_t* flows,
                                 const xlink_router_route_t* routes,
                                 uint64_t* now, uint8_t expected_hops) {
    for (unsigned i = 0; i < 2; ++i) {
        relay->state[i] =
            (xlink_router_link_state_t){.generation = 1, .up = true};
        relay->slots[i] =
            (xlink_router_slot_t){.data = relay->data[i], .capacity = ENVELOPE};
    }
    relay->expected_hops = expected_hops;
    relay->sender = (xlink_network_can_tx_t){.paths = relay->paths, .count = 2};
    relay->receiver =
        (xlink_network_can_rx_t){.router = &relay->router,
                                 .inputs = relay->inputs,
                                 .now = clock_us,
                                 .clock_context = now,
                                 .count = 2,
                                 .requirements = XLINK_TRANSPORT_TRUSTED_LINK};
    relay->config = (xlink_router_config_t){.links = neighbors,
                                            .link_states = relay->state,
                                            .flows = flows,
                                            .routes = routes,
                                            .slots = relay->slots,
                                            .send = checked_send,
                                            .send_context = relay,
                                            .retry_us = 2,
                                            .domain = 1,
                                            .link_count = 2,
                                            .flow_count = 2,
                                            .route_count = 2,
                                            .slot_count = 2};
    return xlink_router_init(&relay->router, &relay->config, *now);
}

#ifdef XLINK_DEMO_SOCKETCAN
static bool socket_link(demo_link_t* link, const char* name) {
    link->source_fd = test_open_can(name);
    link->target_fd = test_open_can(name);
    if (link->source_fd < 0 || link->target_fd < 0) {
        return false;
    }
    const struct can_filter selected = {
        .can_id = link->rx_lane.can_id | CAN_EFF_FLAG,
        .can_mask = CAN_EFF_FLAG | CAN_RTR_FLAG | CAN_EFF_MASK};
    return setsockopt(link->target_fd, SOL_CAN_RAW, CAN_RAW_FILTER, &selected,
                      sizeof(selected)) == 0;
}
#endif

int main(int argc, char* argv[]) {
    /* Client <-> relay 0 (Classic), relay 0 <-> relay 1 (FD),
     * relay 1 <-> server (FD). Each direction has a dedicated CAN channel. */
    static const xlink_router_link_t neighbors[2][2] = {
        {{.interface_id = 1,
          .peer = CLIENT,
          .max_record = ENVELOPE,
          .trusted = true},
         {.interface_id = 2,
          .peer = 11,
          .max_record = ENVELOPE,
          .trusted = true}},
        {{.interface_id = 2,
          .peer = 10,
          .max_record = ENVELOPE,
          .trusted = true},
         {.interface_id = 3,
          .peer = SERVER,
          .max_record = ENVELOPE,
          .trusted = true}}};
    static const xlink_router_flow_t flows[] = {
        {.source_generation = 7,
         .id = 1,
         .ingress = UINT32_C(1),
         .max_residence_us = 40,
         .source = CLIENT,
         .source_endpoint = 10,
         .destination_first = SERVER,
         .destination_last = SERVER,
         .destination_endpoint = 11,
         .max_record = ENVELOPE,
         .kind = XLINK_CANONICAL_REQUEST,
         .traffic_class = 2,
         .requirements = XLINK_TRANSPORT_TRUSTED_LINK},
        {.source_generation = 9,
         .id = 2,
         .ingress = UINT32_C(2),
         .max_residence_us = 40,
         .source = SERVER,
         .source_endpoint = 11,
         .destination_first = CLIENT,
         .destination_last = CLIENT,
         .destination_endpoint = 10,
         .max_record = ENVELOPE,
         .kind = XLINK_CANONICAL_RESPONSE,
         .traffic_class = 2,
         .requirements = XLINK_TRANSPORT_TRUSTED_LINK}};
    static const xlink_router_route_t routes[] = {
        {.first = SERVER, .last = SERVER, .id = 1, .flow = 0, .link = 1},
        {.first = CLIENT, .last = CLIENT, .id = 2, .flow = 1, .link = 0}};

    uint64_t now = 10;
    static demo_link_t links[6];
    static relay_t relay[2];
    endpoint_t nodes[2] = {0};
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(relay_init(&relay[i], neighbors[i], flows, routes, &now,
                         (uint8_t)(1U - i)) == XLINK_OK);
    }
    relay[0].busy_once = true;
    CHECK(demo_can_init(&links[2], 0x120, &now, XLINK_TRANSPORT_SEGMENT_FD,
                        endpoint_input, &nodes[1]) == XLINK_OK);
    CHECK(demo_can_init(&links[5], 0x150, &now, XLINK_TRANSPORT_SEGMENT_CLASSIC,
                        endpoint_input, &nodes[0]) == XLINK_OK);

    const uint8_t incoming[2][2] = {{0, 4}, {1, 3}};
    const uint8_t outgoing[2][2] = {{5, 1}, {4, 2}};
    for (unsigned i = 0; i < 2; ++i) {
        for (unsigned j = 0; j < 2; ++j) {
            uint8_t index = incoming[i][j];
            const xlink_router_link_t* neighbor = &neighbors[i][j];
            relay[i].inputs[j] = (xlink_network_can_ingress_t){
                .lane = &links[index].rx_lane,
                .generation = 1,
                .interface_id = neighbor->interface_id,
                .link = (uint8_t)j};
            CHECK(demo_can_init_raw(&links[index],
                                    UINT32_C(0x100) + 16U * index,
                                    neighbor->interface_id, &now,
                                    index == 0 ? XLINK_TRANSPORT_SEGMENT_CLASSIC
                                               : XLINK_TRANSPORT_SEGMENT_FD,
                                    xlink_network_can_accept,
                                    &relay[i].receiver) == XLINK_OK);
            relay[i].paths[j] = path(&links[outgoing[i][j]], &now,
                                     neighbor->interface_id, neighbor->peer);
        }
    }

#ifdef XLINK_DEMO_SOCKETCAN
    if (argc == 4) {
        for (unsigned i = 0; i < 6; ++i) {
            unsigned physical = i < 3 ? i + 1U : 6U - i;
            CHECK(socket_link(&links[i], argv[physical]));
        }
    } else {
        CHECK(argc == 1);
    }
#else
    (void)argc;
    (void)argv;
#endif

    xlink_messaging_identity_t identity[2] = {0};
    xlink_delivery_peer_t peers[] = {{.generation = 9, .node = SERVER},
                                     {.generation = 7, .node = CLIENT}};
    uint8_t sent, request, reply, scratch[2][ENVELOPE];
    xlink_delivery_pending_t pending = {.bytes = &sent, .capacity = 1};
    xlink_delivery_history_t history = {.request = &request,
                                        .response = &reply,
                                        .request_capacity = 1,
                                        .response_capacity = 1};
    xlink_network_can_path_t paths[] = {path(&links[0], &now, 1, 10),
                                        path(&links[3], &now, 3, 11)};
    xlink_network_can_origin_t origin[2];
    xlink_delivery_config_t config[2];
    xlink_delivery_binding_t binding[2];
    for (unsigned i = 0; i < 2; ++i) {
        bool server = i == 1;
        origin[i] = (xlink_network_can_origin_t){
            .path = &paths[i],
            .scratch = scratch[i],
            .generation = 1,
            .capacity = ENVELOPE,
            .hop_limit = 2,
            .requirements = XLINK_TRANSPORT_TRUSTED_LINK};
        binding[i] =
            (xlink_delivery_binding_t){.context = &nodes[i],
                                       .receive = server ? serve : NULL,
                                       .complete = server ? NULL : complete,
                                       .local_endpoint = (uint16_t)(10U + i),
                                       .peer_endpoint = (uint16_t)(11U - i),
                                       .max_request = 1,
                                       .max_response = 1,
                                       .kind = XLINK_CANONICAL_REQUEST,
                                       .traffic_class = 2,
                                       .feedback_class = 2,
                                       .incoming = server};
        config[i] =
            (xlink_delivery_config_t){.generation = peers[1U - i].generation,
                                      .identity = &identity[i],
                                      .peers = &peers[i],
                                      .bindings = &binding[i],
                                      .pending = server ? NULL : &pending,
                                      .history = server ? &history : NULL,
                                      .send = xlink_network_can_origin_send,
                                      .send_context = &origin[i],
                                      .retry_us = 20,
                                      .retry_span_us = 60,
                                      .residence_us = 40,
                                      .result_hold_us = 50,
                                      .domain = 1,
                                      .node = peers[1U - i].node,
                                      .peer_count = 1,
                                      .binding_count = 1,
                                      .pending_count = !server,
                                      .history_count = server,
                                      .max_attempts = 4};
        CHECK(xlink_delivery_init(&nodes[i].delivery, &config[i], now) ==
              XLINK_OK);
    }

    const uint8_t value = 41;
    xlink_delivery_token_t operation;
    CHECK(xlink_delivery_submit(&nodes[0].delivery, 0, &value, 1, 90, now,
                                &operation) == XLINK_OK);
    for (; now < 90 && !nodes[0].completions; ++now) {
        for (unsigned i = 0; i < 2; ++i) {
            size_t work;
            CHECK(xlink_delivery_step(&nodes[i].delivery, now, 4, &work) ==
                  XLINK_OK);
            CHECK(xlink_router_step(&relay[i].router, now, 2, &work) ==
                  XLINK_OK);
        }
        for (unsigned i = 0; i < 6; ++i) {
            CHECK(demo_can_step(&links[i]) == XLINK_OK);
        }
        if (nodes[1].pending) {
            const uint8_t result = 42;
            CHECK(xlink_delivery_resolve(&nodes[1].delivery, nodes[1].work, 0,
                                         &result, 1, now) == XLINK_OK);
            nodes[1].pending = false;
        }
    }
    CHECK(nodes[1].executions == 1 && nodes[0].completions == 1 &&
          nodes[0].result == 42 && nodes[0].lost_reply && relay[0].retried &&
          relay[0].forwarded == 4 && relay[1].forwarded == 4);
    for (unsigned i = 0; i < 6; ++i) {
        CHECK(links[i].frames > 0 && demo_can_close(&links[i]) == XLINK_OK);
#ifdef XLINK_DEMO_SOCKETCAN
        if (links[i].source_fd >= 0) {
            CHECK(close(links[i].source_fd) == 0 &&
                  close(links[i].target_fd) == 0);
        }
#endif
    }
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(xlink_router_stop(&relay[i].router, now) == XLINK_OK);
        CHECK(xlink_delivery_close(&nodes[i].delivery, now) == XLINK_OK);
    }
    puts("hops=2->1->0 routers=2 calls=1 completions=1 result=42 replay=1");
    return 0;
}
