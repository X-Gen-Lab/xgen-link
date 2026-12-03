/**
 * \file            test_router.c
 * \brief           Static route admission, bounded forwarding and group fanout
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/network/router.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { BUFFER = 80, LINKS = 4, SLOTS = 3 };

typedef struct {
    xlink_router_t router;
    xlink_router_link_t links[LINKS];
    xlink_router_link_state_t states[LINKS];
    xlink_router_node_t node;
    xlink_router_flow_t flows[2];
    xlink_router_route_t routes[5];
    xlink_router_branch_t branches[3];
    xlink_router_group_t group;
    xlink_router_seen_t seen[1];
    xlink_router_slot_t slots[SLOTS];
    uint8_t data[SLOTS][BUFFER];
    xlink_router_config_t config;
    uint8_t observed_bytes[BUFFER];
    size_t observed_size;
    unsigned remote_calls;
    unsigned local_calls;
    unsigned report_count;
    uint16_t observed_peer;
    uint64_t observed_deadline;
    xlink_status_t outcome;
    bool busy;
    bool reject_local;
    bool check_reentry;
} fixture_t;

static xlink_status_t remote(void* context, const xlink_router_link_t* link,
                             uint64_t generation, const uint8_t* data,
                             uint16_t size, uint64_t deadline) {
    fixture_t* f = context;
    if (!generation || size > sizeof(f->observed_bytes)) {
        return XLINK_IO;
    }
    ++f->remote_calls;
    f->observed_peer = link->peer;
    f->observed_deadline = deadline;
    f->observed_size = size;
    memcpy(f->observed_bytes, data, size);
    return f->busy ? XLINK_BUSY : XLINK_OK;
}

static xlink_status_t local(void* context, const xlink_canonical_record_t* r,
                            uint64_t now) {
    fixture_t* f = context;
    ++f->local_calls;
    if (f->check_reentry && xlink_router_stop(&f->router, now) != XLINK_BUSY) {
        return XLINK_CORRUPT;
    }
    return r->payload_size == 1 && r->payload[0] == 42 && !f->reject_local
               ? XLINK_OK
               : XLINK_DENIED;
}

static void report(void* context, uint32_t flow_id, uint8_t link, uint16_t node,
                   xlink_status_t status) {
    fixture_t* f = context;
    ++f->report_count;
    f->outcome = status;
    if (!flow_id || (link == XLINK_ROUTER_LOCAL) != (node != 0)) {
        f->outcome = XLINK_CORRUPT;
    }
}

static void setup(fixture_t* f) {
    for (unsigned i = 0; i < LINKS; ++i) {
        f->links[i] = (xlink_router_link_t){.interface_id = (uint16_t)(1 + i),
                                            .peer = (uint16_t)(21 + i),
                                            .max_record = BUFFER,
                                            .trusted = true};
        f->states[i] = (xlink_router_link_state_t){.generation = 1, .up = true};
    }
    f->node = (xlink_router_node_t){.accept = local,
                                    .context = f,
                                    .generation = 9,
                                    .node = 50,
                                    .active = true};
    f->flows[0] =
        (xlink_router_flow_t){.source_generation = 7,
                              .id = 100,
                              .ingress = 3,
                              .max_residence_us = 30,
                              .source = 10,
                              .source_endpoint = 1,
                              .destination_first = 40,
                              .destination_last = 60,
                              .destination_endpoint = 2,
                              .max_record = BUFFER,
                              .kind = XLINK_CANONICAL_REQUEST,
                              .traffic_class = 2,
                              .requirements = XLINK_TRANSPORT_TRUSTED_LINK};
    f->flows[1] = f->flows[0];
    f->flows[1].id = 101;
    f->flows[1].kind = XLINK_CANONICAL_GROUP_SAMPLE;
    f->flows[1].destination_first = f->flows[1].destination_last = 50;

    f->routes[0] = (xlink_router_route_t){.id = 1, .link = 3};
    f->routes[1] = (xlink_router_route_t){
        .first = 45, .last = 60, .id = 2, .cost = 1, .link = 3};
    f->routes[2] = (xlink_router_route_t){
        .first = 52, .last = 60, .id = 3, .cost = 9, .link = 3};
    f->routes[3] = (xlink_router_route_t){.first = 54,
                                          .last = 54,
                                          .id = 4,
                                          .cost = 99,
                                          .link = 2,
                                          .expires_us = 30};
    f->routes[4] = (xlink_router_route_t){
        .first = 54, .last = 54, .id = 5, .cost = 99, .link = 1};
    f->branches[0] = (xlink_router_branch_t){.link = 2};
    f->branches[1] = (xlink_router_branch_t){.link = 3};
    f->branches[2] =
        (xlink_router_branch_t){.node = 50, .link = XLINK_ROUTER_LOCAL};
    f->group = (xlink_router_group_t){.branches = f->branches,
                                      .generation = 9,
                                      .residence_us = 50,
                                      .flow = 1,
                                      .branch_count = 3};
    for (unsigned i = 0; i < SLOTS; ++i) {
        f->slots[i] = (xlink_router_slot_t){.data = f->data[i],
                                            .capacity = sizeof(f->data[i])};
    }
    f->config = (xlink_router_config_t){.links = f->links,
                                        .link_states = f->states,
                                        .nodes = &f->node,
                                        .flows = f->flows,
                                        .routes = f->routes,
                                        .groups = &f->group,
                                        .slots = f->slots,
                                        .seen = f->seen,
                                        .send = remote,
                                        .send_context = f,
                                        .report = report,
                                        .report_context = f,
                                        .retry_us = 2,
                                        .domain = 4,
                                        .link_count = LINKS,
                                        .node_count = 1,
                                        .flow_count = 2,
                                        .route_count = 5,
                                        .group_count = 1,
                                        .slot_count = SLOTS,
                                        .seen_count = 1};
}

static size_t encode(uint8_t* out, uint16_t target, uint8_t hops, bool to_group,
                     uint32_t seq) {
    const uint8_t payload[] = {42};
    xlink_canonical_record_t record = {
        .source_generation = 7,
        .target_generation = 9,
        .payload = payload,
        .payload_size = sizeof(payload),
        .domain = 4,
        .source = 10,
        .destination = target,
        .source_endpoint = 1,
        .destination_endpoint = 2,
        .kind =
            to_group ? XLINK_CANONICAL_GROUP_SAMPLE : XLINK_CANONICAL_REQUEST,
        .traffic_class = 2,
        .remaining_hops = hops};
    if (to_group) {
        record.identity.sequence = seq;
    } else {
        record.identity.rpc = (xlink_canonical_rpc_t){
            .message_id = 5, .requester_generation = 7, .transaction_id = 6};
    }
    size_t written = 0;
    return xlink_canonical_encode(&record, out, BUFFER, &written) == XLINK_OK
               ? written
               : 0;
}

static int unicast(void) {
    fixture_t f = {0};
    setup(&f);
    /* Reject a protected Flow in a clear-only deployment before opening. */
    f.flows[0].requirements |= XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK;
    CHECK(xlink_router_init(&f.router, &f.config, 0) == XLINK_UNSUPPORTED);
    f.flows[0].requirements = XLINK_TRANSPORT_TRUSTED_LINK;
    CHECK(xlink_router_init(&f.router, &f.config, 0) == XLINK_OK);

    uint8_t wire[BUFFER];
    size_t size = encode(wire, 54, 1, false, 0);
    CHECK(size != 0);
    CHECK(xlink_router_ingress(&f.router, 0, 2, wire, (uint16_t)size, 60, 3) ==
          XLINK_DENIED);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 60, 3) ==
          XLINK_OK);
    uint64_t wake = 0;
    CHECK(xlink_router_next(&f.router, 3, &wake) && wake == 3);
    size_t worked;
    f.busy = true;
    CHECK(xlink_router_step(&f.router, 3, 3, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(f.remote_calls == 1 && f.observed_peer == 23 &&
          f.observed_bytes[0] == 0 && f.observed_deadline == 30 &&
          f.observed_size == size &&
          !memcmp(f.observed_bytes + 1, wire + 1, size - 5));
    uint8_t attempted[BUFFER];
    memcpy(attempted, f.observed_bytes, size);
    memset(wire, 0xcc, sizeof(wire));
    CHECK(xlink_router_next(&f.router, 3, &wake) && wake == 5);
    CHECK(xlink_router_step(&f.router, 4, 3, &worked) == XLINK_OK &&
          worked == 0);
    f.busy = false;
    CHECK(xlink_router_step(&f.router, 5, 3, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 2 && f.report_count == 1 &&
          !memcmp(attempted, f.observed_bytes, size));

    size = encode(wire, 54, 0, false, 0);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 60, 6) ==
          XLINK_DENIED);
    size = encode(wire, 50, 0, false, 0);
    f.reject_local = f.check_reentry = true;
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 60, 6) ==
          XLINK_OK);
    CHECK(xlink_router_step(&f.router, 6, 3, &worked) == XLINK_OK &&
          worked == 1 && f.local_calls == 1 && f.remote_calls == 2 &&
          f.outcome == XLINK_DENIED);
    CHECK(xlink_router_set_node(&f.router, 50, 9, false, 7) == XLINK_OK);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 60, 7) ==
              XLINK_DENIED &&
          f.remote_calls == 2);
    CHECK(xlink_router_set_node(&f.router, 50, 10, true, 7) == XLINK_OK);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 60, 7) ==
          XLINK_DENIED);

    size = encode(wire, 54, 1, false, 0);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 80, 29) ==
          XLINK_OK);
    CHECK(xlink_router_step(&f.router, 30, 3, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 2 && f.outcome == XLINK_TIMEOUT);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 80, 30) ==
          XLINK_OK);
    CHECK(xlink_router_set_link(&f.router, 1, 1, false, 31) == XLINK_OK);
    CHECK(xlink_router_step(&f.router, 31, 3, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 2 && f.outcome == XLINK_DENIED);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 80, 32) ==
          XLINK_OK);
    CHECK(xlink_router_step(&f.router, 32, 3, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 3 && f.observed_peer == 24);
    CHECK(xlink_router_stop(&f.router, 33) == XLINK_OK);
    return 0;
}

static int groups(void) {
    fixture_t f = {0};
    setup(&f);
    CHECK(xlink_router_init(&f.router, &f.config, 0) == XLINK_OK);

    uint8_t unicast_wire[BUFFER], group_wire[BUFFER];
    size_t u = encode(unicast_wire, 54, 1, false, 0);
    size_t g = encode(group_wire, 50, 1, true, 5);
    CHECK(u && g);
    CHECK(xlink_router_ingress(&f.router, 0, 1, unicast_wire, (uint16_t)u, 100,
                               4) == XLINK_OK);
    CHECK(xlink_router_ingress(&f.router, 0, 1, group_wire, (uint16_t)g, 100,
                               4) == XLINK_BUSY);
    size_t worked;
    CHECK(xlink_router_step(&f.router, 4, 3, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 1 && f.local_calls == 0);
    CHECK(xlink_router_ingress(&f.router, 0, 1, group_wire, (uint16_t)g, 100,
                               5) == XLINK_OK);
    CHECK(xlink_router_ingress(&f.router, 1, 1, group_wire, (uint16_t)g, 100,
                               6) == XLINK_DUPLICATE);
    CHECK(xlink_router_step(&f.router, 6, 3, &worked) == XLINK_OK &&
          worked == 3 && f.remote_calls == 3 && f.local_calls == 1 &&
          f.observed_bytes[0] == 0);
    CHECK(xlink_router_ingress(&f.router, 1, 1, group_wire, (uint16_t)g, 100,
                               55) == XLINK_DUPLICATE);
    g = encode(group_wire, 50, 0, true, 6);
    CHECK(xlink_router_ingress(&f.router, 1, 1, group_wire, (uint16_t)g, 100,
                               55) == XLINK_BUSY);
    CHECK(xlink_router_ingress(&f.router, 1, 1, group_wire, (uint16_t)g, 100,
                               56) == XLINK_OK);
    CHECK(xlink_router_step(&f.router, 56, 3, &worked) == XLINK_OK &&
          worked == 1 && f.local_calls == 2 && f.remote_calls == 3);
    CHECK(xlink_router_set_node(&f.router, 50, 9, false, 57) == XLINK_OK);
    g = encode(group_wire, 50, 1, true, 7);
    CHECK(xlink_router_ingress(&f.router, 0, 1, group_wire, (uint16_t)g, 200,
                               107) == XLINK_DENIED);
    CHECK(xlink_router_step(&f.router, 107, 3, &worked) == XLINK_OK &&
          !worked && f.remote_calls == 3 && f.local_calls == 2);
    CHECK(xlink_router_set_node(&f.router, 50, 10, true, 107) == XLINK_OK);
    CHECK(xlink_router_ingress(&f.router, 0, 1, group_wire, (uint16_t)g, 200,
                               107) == XLINK_OK);
    CHECK(xlink_router_step(&f.router, 107, 3, &worked) == XLINK_OK &&
          worked == 3 && f.local_calls == 3 && f.remote_calls == 5);
    CHECK(xlink_router_stop(&f.router, 108) == XLINK_OK);
    return 0;
}

static int origin_and_shared_bus(void) {
    fixture_t f = {0};
    setup(&f);
    f.config.group_count = 0;
    f.config.flow_count = 1;
    f.config.seen_count = 0;
    f.node.node = 10;
    f.node.generation = 7;
    f.flows[0].ingress |= XLINK_ROUTER_LOCAL_ORIGIN;
    f.links[1].interface_id = f.links[0].interface_id;
    f.states[2].up = f.states[3].up = false;
    f.slots[2].data = f.slots[0].data;
    CHECK(xlink_router_init(&f.router, &f.config, 0) == XLINK_INVALID &&
          !f.router.config);
    f.slots[2].data = f.data[2];
    CHECK(xlink_router_init(&f.router, &f.config, 0) == XLINK_OK);

    uint8_t wire[BUFFER];
    size_t size = encode(wire, 54, 0, false, 0);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 50, 1) ==
          XLINK_DENIED);
    CHECK(xlink_router_ingress(&f.router, XLINK_ROUTER_LOCAL, 1, wire,
                               (uint16_t)size, 50, 1) == XLINK_DENIED);
    CHECK(xlink_router_ingress(&f.router, XLINK_ROUTER_LOCAL, 0, wire,
                               (uint16_t)size, 50, 1) == XLINK_OK);
    size_t worked;
    CHECK(xlink_router_step(&f.router, 1, 1, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 1 && f.observed_peer == 22 &&
          !memcmp(f.observed_bytes, wire, size));
    CHECK(xlink_router_stop(&f.router, 2) == XLINK_OK);

    f.node.node = 50;
    f.flows[0].ingress = 3;
    f.links[0].shared_bus = true;
    CHECK(xlink_router_init(&f.router, &f.config, 2) == XLINK_OK);
    size = encode(wire, 54, 1, false, 0);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 50, 2) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_router_stop(&f.router, 2) == XLINK_OK);
    f.links[1].shared_bus = true;
    CHECK(xlink_router_init(&f.router, &f.config, 2) == XLINK_OK);
    CHECK(xlink_router_ingress(&f.router, 0, 1, wire, (uint16_t)size, 50, 2) ==
          XLINK_OK);
    CHECK(xlink_router_step(&f.router, 2, 1, &worked) == XLINK_OK &&
          worked == 1 && f.remote_calls == 2 && f.observed_peer == 22 &&
          f.observed_bytes[0] == 0);
    CHECK(xlink_router_ingress(&f.router, 0, 1, f.observed_bytes,
                               (uint16_t)size, 50, 3) == XLINK_DENIED);
    CHECK(xlink_router_stop(&f.router, 3) == XLINK_OK);
    return 0;
}

int main(void) {
    return unicast() || groups() || origin_and_shared_bus();
}
