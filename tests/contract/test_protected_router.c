/**
 * \file            test_protected_router.c
 * \brief           Enforce protection choice on relay and local admission
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/codec/protected.h>
#include <xlink/network/router.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { MAX_RECORD = 128, EGRESS_PEER = 3 };

typedef struct {
    uint8_t bytes[MAX_RECORD];
    uint16_t size;
    unsigned offers;
    unsigned deliveries;
} observer_t;

static xlink_status_t send(void* context, const xlink_router_link_t* output,
                           uint64_t generation, const uint8_t* wire,
                           uint16_t size, uint64_t expiry) {
    observer_t* observed = context;
    if (output->peer != EGRESS_PEER || generation != 8 || expiry != 30 ||
        size > sizeof(observed->bytes)) {
        return XLINK_CORRUPT;
    }
    ++observed->offers;
    memcpy(observed->bytes, wire, size);
    observed->size = size;
    return XLINK_OK;
}

static xlink_status_t
local(void* context, const xlink_canonical_record_t* record, uint64_t now) {
    (void)record;
    (void)now;
    observer_t* observed = context;
    ++observed->deliveries;
    return XLINK_OK;
}

int main(void) {
    const uint8_t value = 42;
    const xlink_canonical_record_t message = {.source_generation = 3,
                                              .target_generation = 4,
                                              .source = 1,
                                              .destination = 2,
                                              .source_endpoint = 10,
                                              .destination_endpoint = 11,
                                              .traffic_class = 0,
                                              .kind = XLINK_CANONICAL_SAMPLE,
                                              .domain = 1,
                                              .payload = &value,
                                              .payload_size = 1,
                                              .remaining_hops = 1};
    uint8_t plain[MAX_RECORD], protected[MAX_RECORD], queued[MAX_RECORD];
    size_t clear_size;
    xlink_protected_view_t view;
    CHECK(xlink_canonical_encode(&message, plain, sizeof(plain), &clear_size) ==
          XLINK_OK);

    const xlink_router_link_t neighbors[] = {{.interface_id = 1,
                                              .peer = 1,
                                              .max_record = MAX_RECORD,
                                              .trusted = true},
                                             {.interface_id = 2,
                                              .peer = EGRESS_PEER,
                                              .max_record = MAX_RECORD,
                                              .trusted = true}};
    xlink_router_link_state_t states[] = {{.generation = 7, .up = true},
                                          {.generation = 8, .up = true}};
    xlink_router_flow_t flow = {.source_generation = 3,
                                .id = 1,
                                .ingress = UINT32_C(1),
                                .max_residence_us = 20,
                                .source = 1,
                                .source_endpoint = 10,
                                .destination_first = 2,
                                .destination_last = 2,
                                .destination_endpoint = 11,
                                .max_record = MAX_RECORD,
                                .kind = XLINK_CANONICAL_SAMPLE,
                                .requirements =
                                    XLINK_TRANSPORT_REQUIRE_AUTH |
                                    XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK};
    const xlink_router_route_t route = {
        .first = 2, .last = 2, .id = 1, .link = 1};
    xlink_router_slot_t slot = {.data = queued, .capacity = MAX_RECORD};
    observer_t observer = {0};
    xlink_router_node_t owner = {.accept = local,
                                 .context = &observer,
                                 .generation = 4,
                                 .node = 2,
                                 .active = true};
    xlink_router_config_t config = {.links = neighbors,
                                    .link_states = states,
                                    .flows = &flow,
                                    .routes = &route,
                                    .slots = &slot,
                                    .send = send,
                                    .send_context = &observer,
                                    .retry_us = 2,
                                    .domain = 1,
                                    .link_count = 2,
                                    .flow_count = 1,
                                    .route_count = 1,
                                    .slot_count = 1};
    xlink_router_t router = {0};
    CHECK(xlink_router_init(&router, &config, 10) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 7, plain, (uint16_t)clear_size, 50,
                               10) == XLINK_DENIED);
    CHECK(xlink_protected_prepare(plain, clear_size, XLINK_PROTECTED_END, 1, 2,
                                  NULL, protected, sizeof(protected),
                                  &view) == XLINK_OK);
    CHECK(xlink_protected_crc(protected, view.hop.size) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 7, protected,
                               (uint16_t)view.hop.size, 50,
                               10) == XLINK_DENIED);
    const xlink_protected_stamp_t stamp = {.epoch = 7, .reading_us = 1234};
    CHECK(xlink_protected_prepare(plain, clear_size, XLINK_PROTECTED_HOP, 1, 2,
                                  &stamp, protected, sizeof(protected),
                                  &view) == XLINK_OK);
    CHECK(xlink_protected_crc(protected, view.hop.size) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 7, protected,
                               (uint16_t)view.hop.size, 50,
                               10) == XLINK_UNSUPPORTED);
    CHECK(xlink_protected_prepare(plain, clear_size, XLINK_PROTECTED_END, 1, 2,
                                  &stamp, protected, sizeof(protected),
                                  &view) == XLINK_OK);
    /* No provider signs this fixture. Transit preserves even the opaque
     * test tag, and local delivery remains closed without a security edge. */
    memset(protected + (size_t)(view.tag - protected), 0xcf, 16U);
    CHECK(xlink_protected_crc(protected, view.hop.size) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 7, protected,
                               (uint16_t)view.hop.size, 50, 10) == XLINK_OK);
    size_t work;
    CHECK(xlink_router_step(&router, 10, 1, &work) == XLINK_OK && work == 1 &&
          observer.offers == 1);
    CHECK(observer.size == view.hop.size && observer.bytes[0] == 0 &&
          memcmp(observer.bytes + 1, protected + 1, observer.size - 5U) == 0);
    xlink_protected_view_t forwarded;
    CHECK(xlink_protected_inspect(observer.bytes, observer.size, &forwarded) ==
              XLINK_OK &&
          forwarded.counter == 2 && forwarded.stamp.epoch == 7);

    CHECK(xlink_router_stop(&router, 10) == XLINK_OK);
    config.nodes = &owner;
    config.node_count = 1;
    CHECK(xlink_router_init(&router, &config, 10) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 7, protected,
                               (uint16_t)view.hop.size, 50,
                               10) == XLINK_DENIED);
    CHECK(xlink_router_step(&router, 10, 1, &work) == XLINK_OK && work == 0 &&
          observer.offers == 1 && observer.deliveries == 0);
    CHECK(xlink_router_stop(&router, 10) == XLINK_OK);
    flow.requirements = XLINK_TRANSPORT_TRUSTED_LINK;
    CHECK(xlink_router_init(&router, &config, 10) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 7, protected,
                               (uint16_t)view.hop.size, 50,
                               10) == XLINK_DENIED);
    CHECK(xlink_router_ingress(&router, 0, 7, plain, (uint16_t)clear_size, 50,
                               10) == XLINK_OK);
    CHECK(xlink_router_step(&router, 10, 1, &work) == XLINK_OK && work == 1 &&
          observer.deliveries == 1);
    return 0;
}
