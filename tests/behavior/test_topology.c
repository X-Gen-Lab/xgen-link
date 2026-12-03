/**
 * \file            test_topology.c
 * \brief           Authenticated link-state changes through runtime egress
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink/security.h"
#include "xlink/topology.h"
#include "xlink/wire.h"

#include <stddef.h>
#include <stdio.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "topology:%d: %s\n", __LINE__, #expr);             \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef union {
    max_align_t alignment;
    uint8_t bytes[8192];
} workspace_t;

static xlink_status_t count_tx(void* context, uint32_t next, const uint8_t* p,
                               size_t len, uint8_t priority) {
    (void)priority;
    xlink_msg_t m;
    if (xlink_wire_decode(p, len, &m) != XLINK_OK || m.destination != 4) {
        return XLINK_CORRUPT;
    }
    *(uint32_t*)context = next;
    return XLINK_OK;
}

static xlink_status_t sink(void* ctx, const xlink_msg_t* m, uint32_t now) {
    (void)ctx;
    (void)m;
    (void)now;
    return XLINK_OK;
}

static xlink_status_t send_to_four(xlink_runtime_t* rt, uint32_t now) {
    const xlink_msg_t m = {.source = 1,
                           .destination = 4,
                           .session = 1,
                           .type = XLINK_DATA,
                           .hops = 6};
    xlink_status_t status = xlink_runtime_send(rt, &m);
    if (status == XLINK_OK) {
        size_t attempts;
        status = xlink_runtime_poll(rt, now, 8, &attempts);
    }
    return status;
}

static xlink_status_t snapshot(xlink_topology_t* graph, uint16_t from,
                               uint32_t revision, uint32_t lease,
                               const xlink_adjacency_t* neighbors, size_t count,
                               uint8_t flags, uint32_t now) {
    uint8_t body[64];
    size_t len;
    xlink_status_t status = xlink_topology_encode(
        revision, lease, neighbors, count, body, sizeof(body), &len);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_msg_t m = {.source = from,
                     .destination = 1,
                     .session = from,
                     .type = XLINK_EVENT,
                     .port = XLINK_PORT_TOPOLOGY,
                     .flags = flags,
                     .payload = body,
                     .payload_len = (uint16_t)len};
    return xlink_topology_observe(graph, &m, now);
}

static int check_mesh(void) {
    workspace_t run_mem, graph_mem;
    xlink_runtime_t* rt;
    xlink_topology_t* graph;
    uint32_t next_hop = 0;
    xlink_interface_t ports[] = {{.id = 10,
                                  .max_packet = 128,
                                  .transmit = count_tx,
                                  .context = &next_hop},
                                 {.id = 20,
                                  .max_packet = 128,
                                  .transmit = count_tx,
                                  .context = &next_hop}};
    const xlink_node_config_t owner = {.id = 1, .session = 1, .receive = sink};
    const xlink_queue_class_t queue = {.count = 5, .packet_size = 128};
    xlink_runtime_config_t rc = {.nodes = &owner,
                                 .node_count = 1,
                                 .interfaces = ports,
                                 .interface_count = 2,
                                 .queues = &queue,
                                 .queue_class_count = 1,
                                 .learned_capacity = 6};
    CHECK(xlink_runtime_init(&rc, run_mem.bytes, sizeof(run_mem.bytes), &rt) ==
          XLINK_OK);
    const xlink_topology_origin_t origins[] = {{1, 1}, {2, 2}, {3, 3}, {4, 4}};
    const xlink_topology_link_t links[] = {
        {.neighbor = 3, .cost = 1, .interface_id = 20, .next_hop = 103},
        {.neighbor = 2, .cost = 1, .interface_id = 10, .next_hop = 102}};
    xlink_topology_config_t gc = {.local = 1,
                                  .origins = origins,
                                  .origin_count = 4,
                                  .links = links,
                                  .link_count = 2,
                                  .max_neighbors = 3,
                                  .max_lease_ms = 200};
    size_t bytes, alignment;
    CHECK(xlink_topology_requirements(&gc, &bytes, &alignment) == XLINK_OK &&
          bytes <= sizeof(graph_mem));
    CHECK(xlink_topology_init(&gc, graph_mem.bytes, bytes - 1, &graph) ==
          XLINK_NO_SPACE);
    CHECK(xlink_topology_init(&gc, graph_mem.bytes, bytes, &graph) == XLINK_OK);
    uint32_t now = UINT32_MAX - 40U;
    const xlink_adjacency_t via_two[] = {{1, 1}, {4, 1}};
    const xlink_adjacency_t via_three[] = {{1, 1}, {4, 2}};
    CHECK(snapshot(graph, 2, 1, 100, via_two, 2, 0, now) == XLINK_DENIED);
    CHECK(snapshot(graph, 2, 1, 100, via_two, 2, XLINK_F_SECURE, now) ==
          XLINK_OK);
    CHECK(snapshot(graph, 2, 1, 120, via_two, 2, XLINK_F_SECURE, now) ==
          XLINK_DUPLICATE);
    CHECK(snapshot(graph, 3, 1, 150, via_three, 2, XLINK_F_SECURE, now) ==
          XLINK_OK);
    const xlink_adjacency_t unknown[] = {{7, 3}};
    CHECK(snapshot(graph, 3, 2, 150, unknown, 1, XLINK_F_SECURE, now) !=
          XLINK_OK);
    CHECK(xlink_topology_apply(graph, rt, now) == XLINK_OK);
    uint32_t delay;
    CHECK(xlink_topology_deadline(graph, now, &delay) && delay == 100);
    CHECK(send_to_four(rt, now) == XLINK_OK && next_hop == 102);
    CHECK(xlink_runtime_interface_set_up(rt, 10, false) == XLINK_OK);
    CHECK(send_to_four(rt, now) == XLINK_OK && next_hop == 103);
    CHECK(xlink_runtime_interface_set_up(rt, 10, true) == XLINK_OK);

    /* A positive-cost cycle through the local router supplies no alternate. */
    const xlink_adjacency_t back_only[] = {{1, 1}};
    CHECK(snapshot(graph, 3, 2, 150, back_only, 1, XLINK_F_SECURE, now) ==
          XLINK_OK);
    CHECK(xlink_topology_apply(graph, rt, now) == XLINK_OK);
    CHECK(xlink_runtime_interface_set_up(rt, 10, false) == XLINK_OK);
    CHECK(send_to_four(rt, now) == XLINK_NOT_FOUND);
    CHECK(xlink_runtime_interface_set_up(rt, 10, true) == XLINK_OK);
    CHECK(snapshot(graph, 3, 3, 150, via_three, 2, XLINK_F_SECURE, now) ==
          XLINK_OK);
    CHECK(xlink_topology_set_link(graph, 1, false) == XLINK_OK);
    CHECK(xlink_topology_apply(graph, rt, now) == XLINK_OK);
    CHECK(send_to_four(rt, now) == XLINK_OK && next_hop == 103);
    CHECK(xlink_topology_set_link(graph, 1, true) == XLINK_OK);
    CHECK(xlink_topology_apply(graph, rt, now + 101) == XLINK_OK);
    CHECK(send_to_four(rt, now + 101) == XLINK_OK && next_hop == 103);
    CHECK(snapshot(graph, 2, 1, 100, via_two, 2, XLINK_F_SECURE, now + 101) ==
          XLINK_DUPLICATE);
    CHECK(snapshot(graph, 3, 4, 0, NULL, 0, XLINK_F_SECURE, now + 101) ==
          XLINK_OK);
    CHECK(xlink_topology_apply(graph, rt, now + 101) == XLINK_OK);
    CHECK(send_to_four(rt, now + 101) == XLINK_NOT_FOUND);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
    return 0;
}

#if XLINK_HAS_OPENSSL
static int check_authenticated_ingress(void) {
    static const xlink_openssl_key_t keys[] = {
        {.id = 5, .bytes = {0x12, 0x34}}};
    static const xlink_openssl_keyring_t ring = {keys, 1};
    xlink_security_t source = {0}, manager = {0};
    uint8_t st[128], sr[128], mt[128], mr[128], payload[32], packet[128];
    xlink_security_state_t state_source, state_manager;
    const xlink_security_peer_t source_peer = {.node = 1,
                                               .session = 1,
                                               .tx_key = 5,
                                               .rx_key = 5,
                                               .tx_prefix = 9,
                                               .rx_prefix = 7};
    const xlink_security_peer_t manager_peer = {.node = 2,
                                                .session = 2,
                                                .tx_key = 5,
                                                .rx_key = 5,
                                                .tx_prefix = 7,
                                                .rx_prefix = 9};
    xlink_security_config_t kc = {.node = 2,
                                  .session = 2,
                                  .peers = &source_peer,
                                  .peer_count = 1,
                                  .state = &state_source,
                                  .tx_storage = st,
                                  .tx_size = sizeof(st),
                                  .rx_storage = sr,
                                  .rx_size = sizeof(sr),
                                  .ops = &xlink_openssl_chacha20_poly1305,
                                  .provider = &ring};
    CHECK(xlink_security_init(&source, &kc) == XLINK_OK);
    kc.node = 1;
    kc.session = 1;
    kc.peers = &manager_peer;
    kc.state = &state_manager;
    kc.tx_storage = mt;
    kc.rx_storage = mr;
    CHECK(xlink_security_init(&manager, &kc) == XLINK_OK);
    workspace_t graph_mem, runtime_mem;
    const xlink_topology_origin_t origins[] = {{1, 1}, {2, 2}, {4, 4}};
    const xlink_topology_link_t link = {
        .neighbor = 2, .cost = 1, .interface_id = 10, .next_hop = 102};
    const xlink_topology_config_t tc = {.local = 1,
                                        .origins = origins,
                                        .origin_count = 3,
                                        .links = &link,
                                        .link_count = 1,
                                        .max_neighbors = 2,
                                        .max_lease_ms = 1000};
    xlink_topology_t* graph;
    CHECK(xlink_topology_init(&tc, graph_mem.bytes, sizeof(graph_mem),
                              &graph) == XLINK_OK);
    uint32_t next_hop = 0;
    const xlink_interface_t iface = {.id = 10,
                                     .max_packet = 128,
                                     .transmit = count_tx,
                                     .context = &next_hop};
    const xlink_queue_class_t queue = {.packet_size = 128, .count = 4};
    const xlink_node_config_t nodes[] = {
        {.id = 1,
         .session = 1,
         .receive = xlink_topology_observe,
         .context = graph,
         .require_security = true,
         .seal = xlink_security_seal,
         .open = xlink_security_open,
         .security_context = &manager},
        {.id = 5, .session = 5, .receive = sink}};
    const xlink_runtime_config_t rc = {.nodes = nodes,
                                       .node_count = 2,
                                       .interfaces = &iface,
                                       .interface_count = 1,
                                       .learned_capacity = 4,
                                       .queues = &queue,
                                       .queue_class_count = 1};
    xlink_runtime_t* rt;
    CHECK(xlink_runtime_init(&rc, runtime_mem.bytes, sizeof(runtime_mem),
                             &rt) == XLINK_OK);
    const xlink_adjacency_t edge = {4, 9};
    size_t len, packet_len, work;
    CHECK(xlink_topology_encode(1, 100, &edge, 1, payload, sizeof(payload),
                                &len) == XLINK_OK);
    xlink_msg_t event = {.source = 2,
                         .session = 2,
                         .destination = 1,
                         .type = XLINK_EVENT,
                         .hops = 1,
                         .port = XLINK_PORT_TOPOLOGY,
                         .flags = XLINK_F_SECURE,
                         .payload = payload,
                         .payload_len = (uint16_t)len};
    xlink_msg_t sealed;
    CHECK(xlink_security_seal(&source, &event, &sealed) == XLINK_OK);
    CHECK(xlink_wire_encode(&sealed, packet, sizeof(packet), &packet_len) ==
          XLINK_OK);
    /* Change an authenticated field and produce a structurally valid packet. */
    sealed.sequence++;
    CHECK(xlink_wire_encode(&sealed, packet, sizeof(packet), &packet_len) ==
          XLINK_OK);
    CHECK(xlink_runtime_ingress(rt, 10, 102, packet, packet_len) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 0, 4, &work) == XLINK_DENIED);
    CHECK(xlink_topology_apply(graph, rt, 0) == XLINK_OK);
    const xlink_msg_t data = {.source = 5,
                              .session = 5,
                              .destination = 4,
                              .type = XLINK_DATA,
                              .hops = 3};
    CHECK(xlink_runtime_send(rt, &data) == XLINK_NOT_FOUND);
    sealed.sequence--;
    CHECK(xlink_wire_encode(&sealed, packet, sizeof(packet), &packet_len) ==
          XLINK_OK);
    CHECK(xlink_runtime_ingress(rt, 10, 102, packet, packet_len) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 1, 4, &work) == XLINK_OK);
    CHECK(xlink_topology_apply(graph, rt, 1) == XLINK_OK);
    CHECK(xlink_runtime_send(rt, &data) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 1, 4, &work) == XLINK_OK && next_hop == 102);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
    xlink_security_deinit(&source);
    xlink_security_deinit(&manager);
    return 0;
}
#endif

int main(void) {
#if XLINK_HAS_OPENSSL
    if (check_authenticated_ingress() != 0) {
        return 1;
    }
#endif
    return check_mesh();
}
