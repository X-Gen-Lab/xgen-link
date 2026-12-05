/**
 * \file            transport_peer.h
 * \brief           Two independently owned endpoint deployments for M3 tests
 * \author          X-Gen Lab
 */
#ifndef TEST_TRANSPORT_PEER_H
#define TEST_TRANSPORT_PEER_H

#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/can/endpoint.h>

enum { TEST_MAX_PAYLOAD = 256 };

typedef struct {
    uint32_t id;
    uint16_t schema, size, endpoint;
    uint8_t kind;
} test_schema_t;

static const test_schema_t test_schemas[] = {
    {70002, 2, 0, 0x42, XLINK_KERNEL_SAMPLE},
    {70001, 1, 4, 0x40, XLINK_KERNEL_SAMPLE},
    {70003, 3, 8, 0x44, XLINK_KERNEL_SAMPLE},
    {70004, 4, 256, 0x46, XLINK_KERNEL_SAMPLE},
    {70005, 5, 2, 0x50, XLINK_KERNEL_REQUEST},
    {70006, 6, 2, 0x51, XLINK_KERNEL_RESPONSE}};

typedef struct {
    xlink_kernel_t kernel;
    xlink_kernel_node_t nodes[2];
    xlink_kernel_flow_t flow;
    xlink_kernel_slot_t slot;
    xlink_kernel_rpc_t identity;
    xlink_kernel_config_t config;
    xlink_transport_rx_lane_t lane;
    xlink_transport_map_t map;
    xlink_transport_endpoint_t port;
    uint64_t now, expiry;
    uint8_t copy[TEST_MAX_PAYLOAD];
    unsigned calls;
    bool matched;
} test_peer_t;

static inline xlink_kernel_message_t
test_message(const xlink_kernel_flow_t* f, xlink_kernel_rpc_t* rpc,
             uint8_t bytes[static TEST_MAX_PAYLOAD]) {
    if (f->size > TEST_MAX_PAYLOAD) {
        abort();
    }
    xlink_kernel_message_t m = {
        .source_generation = f->source == 0x101 ? 7U : 9U,
        .target_generation = f->destination == 0x101 ? 7U : 9U,
        .size = f->size,
        .data = bytes};
    if (f->kind == XLINK_KERNEL_SAMPLE) {
        m.sequence = UINT32_C(0x01020304);
        for (uint16_t i = 0; i < f->size; ++i) {
            bytes[i] = (uint8_t)i;
        }
        if (f->schema == 1U) {
            const uint8_t velocity[] = {0x85, 0xff, 0x2d, 0};
            memcpy(bytes, velocity, sizeof(velocity));
        }
    } else {
        bool request = f->kind == XLINK_KERNEL_REQUEST;
        *rpc = (xlink_kernel_rpc_t){.message_id = request ? 32U : 136U,
                                    .requester_generation = 7,
                                    .transaction_id = 64};
        m.rpc = rpc;
        bytes[0] = request ? 1U : 42U;
        bytes[1] = 0;
    }
    return m;
}

static inline void test_observe(void* context, const xlink_kernel_flow_t* f,
                                const xlink_kernel_message_t* m) {
    test_peer_t* peer = context;
    xlink_kernel_rpc_t rpc;
    uint8_t bytes[TEST_MAX_PAYLOAD];
    xlink_kernel_message_t expected = test_message(&peer->flow, &rpc, bytes);
    ++peer->calls;
    peer->matched =
        f == &peer->flow &&
        m->source_generation == expected.source_generation &&
        m->target_generation == expected.target_generation &&
        m->sequence == expected.sequence && m->size == expected.size &&
        (!m->size || !memcmp(m->data, bytes, m->size)) &&
        (m->rpc != NULL) == (expected.rpc != NULL) &&
        (!m->rpc || (m->rpc->message_id == rpc.message_id &&
                     m->rpc->requester_generation == rpc.requester_generation &&
                     m->rpc->transaction_id == rpc.transaction_id &&
                     m->rpc->outcome == rpc.outcome));
}

static inline uint64_t test_clock(void* context) {
    return ((const test_peer_t*)context)->now;
}

static inline xlink_status_t
test_peer_init(test_peer_t* p, const test_schema_t* s, uint8_t mode,
               bool publisher, const xlink_transport_freshness_t* freshness) {
    if (!publisher && s->size > sizeof(p->copy)) {
        return XLINK_NO_SPACE;
    }
    bool response = s->kind == XLINK_KERNEL_RESPONSE;
    uint16_t source = response ? 0x102 : 0x101,
             destination = response ? 0x101 : 0x102;
    p->nodes[0].id = publisher ? source : destination;
    p->nodes[1].id = publisher ? destination : source;
    p->flow = (xlink_kernel_flow_t){
        .id = s->id,
        .source = source,
        .destination = destination,
        .source_endpoint = s->endpoint,
        .destination_endpoint =
            (uint16_t)(response ? s->endpoint - 1U : s->endpoint + 1U),
        .schema = s->schema,
        .size = s->size,
        .window = s->kind == XLINK_KERNEL_SAMPLE ? 1024U : 0U,
        .kind = s->kind,
        .traffic_class = s->kind == XLINK_KERNEL_SAMPLE
                             ? XLINK_KERNEL_REALTIME
                             : XLINK_KERNEL_TRANSACTIONAL,
        .timed = freshness != NULL,
        .receive = publisher ? NULL : test_observe,
        .context = p};
    if (!publisher) {
        p->slot = (xlink_kernel_slot_t){
            .data = p->copy,
            .capacity = s->size,
            .rpc = s->kind == XLINK_KERNEL_SAMPLE ? NULL : &p->identity,
            .expires_us = freshness ? &p->expiry : NULL};
    }
    p->config = (xlink_kernel_config_t){.domain = 1,
                                        .nodes = p->nodes,
                                        .node_count = 2,
                                        .flows = &p->flow,
                                        .slots = &p->slot,
                                        .flow_count = 1,
                                        .now = test_clock,
                                        .clock_context = p,
                                        .peer_count = 1};
    xlink_status_t status = xlink_kernel_init(&p->kernel, &p->config);
    if (status == XLINK_OK)
        status = xlink_kernel_bind(&p->kernel, 0x101, 7);
    if (status == XLINK_OK)
        status = xlink_kernel_bind(&p->kernel, 0x102, 9);
    if (status != XLINK_OK)
        return status;
    p->lane = (xlink_transport_rx_lane_t){
        .can_id = UINT32_C(0x08000123),
        .peer = p->nodes[1].id,
        .channel = 1,
        .max_record = mode == XLINK_TRANSPORT_COMPACT ? 8U : 512U,
        .mode = mode,
        .lifetime_us = 2000,
        .silence_us = 5000,
        .residence_us = 100,
        .rate_hz = 100,
        .burst = 1,
        .window = mode == XLINK_TRANSPORT_COMPACT ? 1024U : 16U};
    p->map =
        (xlink_transport_map_t){.lane = &p->lane,
                                .freshness = freshness,
                                .generation = 11,
                                .source_generation = response ? 9U : 7U,
                                .target_generation = response ? 7U : 9U,
                                .flow_id = s->id,
                                .requirements = XLINK_TRANSPORT_TRUSTED_LINK};
    return xlink_transport_endpoint_init(&p->port, &p->kernel, 23, &p->map, 1);
}
#endif
