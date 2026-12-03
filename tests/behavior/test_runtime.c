/**
 * \file            test_runtime.c
 * \brief           Runtime ownership, dispatch and routing behavior
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/config.h>
#include <xlink/runtime.h>
#include <xlink/wire.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);         \
            abort();                                                           \
        }                                                                      \
    } while (0)

typedef union {
    max_align_t alignment;
    uint8_t bytes[16384];
} storage_t;

typedef struct {
    unsigned count;
    unsigned busy;
    uint32_t next_hop;
    uint8_t priority;
    uint8_t payload[16];
    xlink_msg_t message;
    uint16_t order[16];
} capture_t;

static xlink_status_t received(void* context, const xlink_msg_t* message,
                               uint32_t now_ms) {
    (void)now_ms;
    capture_t* capture = context;
    if (capture->busy != 0U) {
        --capture->busy;
        return XLINK_BUSY;
    }
    CHECK(capture->count < 16U);
    capture->order[capture->count++] = message->port;
    capture->message = *message;
    if (message->payload_len != 0U) {
        CHECK(message->payload_len <= sizeof(capture->payload));
        memcpy(capture->payload, message->payload, message->payload_len);
    }
    return XLINK_OK;
}

static xlink_status_t sent(void* context, uint32_t hop, const uint8_t* packet,
                           size_t size, uint8_t priority) {
    capture_t* capture = context;
    xlink_msg_t message;
    CHECK(xlink_wire_decode(packet, size, &message) == XLINK_OK);
    capture->next_hop = hop;
    capture->priority = priority;
    return received(context, &message, 0U);
}

static xlink_msg_t make_message(uint16_t source, uint16_t dest, uint16_t port) {
    const xlink_msg_t message = {.session = 1U,
                                 .source = source,
                                 .destination = dest,
                                 .port = port,
                                 .type = XLINK_DATA,
                                 .hops = 4U};
    return message;
}

static xlink_runtime_t* setup(storage_t* memory,
                              const xlink_runtime_config_t* cfg) {
    size_t size;
    size_t alignment;
    xlink_runtime_t* runtime = NULL;
    CHECK(xlink_runtime_requirements(cfg, &size, &alignment) == XLINK_OK);
    CHECK(size <= sizeof(memory->bytes) && alignment <= _Alignof(storage_t));
    CHECK(xlink_runtime_init(cfg, memory->bytes, size - 1U, &runtime) ==
          XLINK_NO_SPACE);
    CHECK(runtime == NULL);
    CHECK(xlink_runtime_init(cfg, memory->bytes, size, &runtime) == XLINK_OK);
    return runtime;
}

static void local_dispatch(void) {
    storage_t memory;
    capture_t source = {0}, target = {.busy = 1U};
    xlink_traffic_stats_t tx_counts = {.tx_bytes = UINT32_MAX - 1U},
                          rx_counts = {0};
    const xlink_node_config_t nodes[] = {{.id = 1,
                                          .session = 1,
                                          .receive = received,
                                          .context = &source,
                                          .stats = &tx_counts},
                                         {.id = 2,
                                          .session = 1,
                                          .receive = received,
                                          .context = &target,
                                          .stats = &rx_counts}};
    const xlink_queue_class_t queue = {.packet_size = 64, .count = 3};
    const xlink_runtime_config_t cfg = {.nodes = nodes,
                                        .node_count = 2,
                                        .queues = &queue,
                                        .queue_class_count = 1};
    xlink_runtime_t* runtime = setup(&memory, &cfg);
    uint8_t payload[] = {42};
    xlink_msg_t message = make_message(1, 2, 7);
    message.payload = payload;
    message.payload_len = 1;
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_OK);
    payload[0] = 1;
    CHECK(target.count == 0U);
    size_t work = 0U;
    uint32_t delay;
    CHECK(xlink_runtime_poll(runtime, UINT32_MAX, 1, &work) == XLINK_BUSY &&
          work == 1U);
    CHECK(xlink_runtime_deadline(runtime, UINT32_MAX, &delay) && delay == 1U);
    CHECK(xlink_runtime_poll(runtime, 0, 1, &work) == XLINK_OK && work == 1U);
    CHECK(target.count == 1U && target.payload[0] == 42U);
    CHECK(tx_counts.tx_packets == 1U && tx_counts.tx_bytes == UINT32_MAX &&
          rx_counts.rx_bytes == 23U && rx_counts.rx_packets == 1U);
    CHECK(!xlink_runtime_deadline(runtime, 0, &delay));
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_OK);
    CHECK(xlink_runtime_remove_node(runtime, 2) == XLINK_OK);
    CHECK(xlink_runtime_poll(runtime, 0, 2, &work) == XLINK_OK && work == 0U);
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_NOT_FOUND);
    CHECK(xlink_runtime_add_node(runtime, &nodes[1]) == XLINK_OK);
    CHECK(xlink_runtime_add_node(runtime, &nodes[1]) == XLINK_INVALID);
    CHECK(xlink_runtime_destroy(runtime) == XLINK_OK);
}

static void qos_and_storage(void) {
    storage_t memory;
    capture_t target = {0};
    const xlink_node_config_t nodes[] = {
        {.id = 1, .session = 1, .receive = received, .context = &target},
        {.id = 2, .session = 1, .receive = received, .context = &target}};
    const xlink_queue_class_t queues[] = {
        {.packet_size = 64, .count = 4},
        {.packet_size = 96, .count = 1, .feedback_only = true}};
    const xlink_runtime_config_t cfg = {.nodes = nodes,
                                        .node_count = 2,
                                        .queues = queues,
                                        .queue_class_count = 2,
                                        .priority_burst = 2,
                                        .reserved_feedback = 1,
                                        .queue_lifetime_ms = 20};
    xlink_runtime_t* runtime = setup(&memory, &cfg);
    xlink_msg_t message = make_message(1, 2, 9);
    message.priority = 7;
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_OK);
    message.priority = 0;
    for (size_t i = 0; i < 3; ++i) {
        message.port = (uint16_t)(20U + i);
        CHECK(xlink_runtime_send(runtime, &message) == XLINK_OK);
    }
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_BUSY);
    uint8_t reference[XLINK_REFERENCE_SIZE];
    xlink_wire_reference(reference, 1U, 1U);
    message.type = XLINK_ACK;
    message.port = 33;
    message.extensions = reference;
    message.extensions_len = XLINK_REFERENCE_SIZE;
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_OK);
    CHECK(xlink_runtime_send(runtime, &message) == XLINK_BUSY);
    size_t work;
    CHECK(xlink_runtime_poll(runtime, 0, 4, &work) == XLINK_OK && work == 4U);
    CHECK(target.order[0] == 20U && target.order[1] == 21U &&
          target.order[2] == 9U && target.order[3] == 22U);
    CHECK(xlink_runtime_poll(runtime, 20, 1, &work) == XLINK_TIMEOUT &&
          work == 1U);
    xlink_runtime_stats_t stats;
    CHECK(xlink_runtime_stats(runtime, &stats) == XLINK_OK &&
          stats.queued == 0U && stats.high_watermark == 5U &&
          stats.backpressure == 2U && stats.delivered == 4U);
    CHECK(xlink_runtime_destroy(runtime) == XLINK_OK);
}

typedef struct {
    xlink_runtime_t* runtime;
    unsigned count;
} reply_t;

static xlink_status_t reply(void* context, const xlink_msg_t* m, uint32_t now) {
    reply_t* state = context;
    size_t attempts;
    CHECK(xlink_runtime_poll(state->runtime, now, 1, &attempts) == XLINK_BUSY);
    CHECK(xlink_runtime_destroy(state->runtime) == XLINK_BUSY);
    CHECK(xlink_runtime_remove_node(state->runtime, m->source) == XLINK_BUSY);
    uint8_t reference[XLINK_REFERENCE_SIZE];
    xlink_wire_reference(reference, m->session, m->sequence);
    xlink_msg_t msg = make_message(m->destination, m->source, m->port);
    msg.type = XLINK_RESPONSE;
    msg.extensions = reference;
    msg.extensions_len = XLINK_REFERENCE_SIZE;
    CHECK(xlink_runtime_send(state->runtime, &msg) == XLINK_OK);
    ++state->count;
    return XLINK_OK;
}

static void callback_reply(void) {
    storage_t memory;
    capture_t sink = {0};
    reply_t handler = {0};
    const xlink_node_config_t nodes[] = {
        {.id = 1, .session = 1, .receive = received, .context = &sink},
        {.id = 2, .session = 1, .receive = reply, .context = &handler}};
    const xlink_queue_class_t q = {.packet_size = 64, .count = 2};
    const xlink_runtime_config_t cfg = {.nodes = nodes,
                                        .node_count = 2,
                                        .queues = &q,
                                        .queue_class_count = 1,
                                        .reserved_feedback = 1};
    handler.runtime = setup(&memory, &cfg);
    xlink_msg_t request = make_message(1, 2, 7);
    request.type = XLINK_REQUEST;
    CHECK(xlink_runtime_send(handler.runtime, &request) == XLINK_OK);
    CHECK(xlink_runtime_send(handler.runtime, &request) == XLINK_BUSY);
    size_t attempts;
    CHECK(xlink_runtime_poll(handler.runtime, 0, 1, &attempts) == XLINK_OK &&
          attempts == 1U);
    CHECK(handler.count == 1U && sink.count == 0U);
    CHECK(xlink_runtime_poll(handler.runtime, 0, 1, &attempts) == XLINK_OK &&
          sink.count == 1U);
    CHECK(sink.message.type == XLINK_RESPONSE && sink.message.source == 2U);
    CHECK(xlink_runtime_destroy(handler.runtime) == XLINK_OK);
}

static size_t encode(const xlink_msg_t* msg, uint8_t* packet, size_t capacity) {
    size_t written;
    CHECK(xlink_wire_encode(msg, packet, capacity, &written) == XLINK_OK);
    return written;
}

static bool check_neighbor(void* ctx, uint8_t iface, uint32_t previous,
                           const xlink_msg_t* msg) {
    (void)ctx;
    return iface == 7U && previous == 91U && msg->port == 11U;
}

static void interface_admission(void) {
    storage_t memory;
    capture_t sink = {0}, driver = {0};
    const xlink_node_config_t node = {.id = 2,
                                      .session = 1,
                                      .max_packet = 48,
                                      .receive = received,
                                      .context = &sink,
                                      .authorize = check_neighbor};
    const xlink_interface_t iface = {.id = 7,
                                     .max_packet = 128,
                                     .transmit = sent,
                                     .context = &driver,
                                     .max_queued = 1};
    const xlink_route_t route = {
        .first = 0, .last = 0, .interface_id = 7, .next_hop = 99};
    const xlink_queue_class_t q = {.packet_size = 64, .count = 4};
    const xlink_runtime_config_t cfg = {.nodes = &node,
                                        .node_count = 1,
                                        .routes = &route,
                                        .route_count = 1,
                                        .interfaces = &iface,
                                        .interface_count = 1,
                                        .queues = &q,
                                        .queue_class_count = 1};
    xlink_runtime_t* rt = setup(&memory, &cfg);
    xlink_msg_t m = make_message(9, 2, 11);
    uint8_t bytes[128];
    size_t size = encode(&m, bytes, sizeof(bytes)), work;
    CHECK(xlink_runtime_ingress(rt, 8, 91, bytes, size) == XLINK_NOT_FOUND);
    CHECK(xlink_runtime_ingress(rt, 7, 90, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_ingress(rt, 7, 91, bytes, size) == XLINK_BUSY);
    CHECK(xlink_runtime_poll(rt, 0, 1, &work) == XLINK_DENIED &&
          sink.count == 0U);
    CHECK(xlink_runtime_ingress(rt, 7, 91, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 0, 1, &work) == XLINK_OK && sink.count == 1U);
    bytes[size - 1U] ^= 1U;
    CHECK(xlink_runtime_ingress(rt, 7, 91, bytes, size) == XLINK_CORRUPT);
    const uint8_t big[31] = {0};
    m.payload = big;
    m.payload_len = sizeof(big);
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 7, 91, bytes, size) == XLINK_NO_SPACE);
    m = make_message(2, 9, 1);
    m.session = 2;
    CHECK(xlink_runtime_send(rt, &m) == XLINK_DENIED);
    m.session = 1;
    CHECK(xlink_runtime_send(rt, &m) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 0, 1, &work) == XLINK_OK &&
          driver.next_hop == 99U);
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 7, 91, bytes, size) == XLINK_DENIED);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}

#if XLINK_HAS_ROUTING
static void route_and_forward(void) {
    storage_t memory;
    capture_t a = {0}, b = {.busy = 1};
    const xlink_interface_t ifaces[] = {
        {.id = 4, .max_packet = 160, .transmit = sent, .context = &a},
        {.id = 9, .max_packet = 96, .transmit = sent, .context = &b}};
    const xlink_route_t routes[] = {
        {.first = 0, .last = 0, .interface_id = 4, .next_hop = 18},
        {.first = 10,
         .last = 25,
         .interface_id = 9,
         .next_hop = 22,
         .metric = 1},
        {.first = 12,
         .last = 12,
         .interface_id = 4,
         .next_hop = 31,
         .metric = 7}};
    const xlink_queue_class_t q = {.packet_size = 128, .count = 3};
    const xlink_runtime_config_t cfg = {.routes = routes,
                                        .route_count = 3,
                                        .interfaces = ifaces,
                                        .interface_count = 2,
                                        .queues = &q,
                                        .queue_class_count = 1,
                                        .forward = true,
                                        .learned_capacity = 2};
    xlink_runtime_t* rt = setup(&memory, &cfg);
    xlink_msg_t m = make_message(7, 11, 3);
    uint8_t bytes[160];
    size_t work, size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 4, 41, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 1, 1, &work) == XLINK_BUSY);
    CHECK(xlink_runtime_poll(rt, 2, 1, &work) == XLINK_OK);
    CHECK(b.count == 1U && b.next_hop == 22U && b.message.hops == 3U &&
          b.message.destination == 11U && b.message.source == 7U);
    CHECK(bytes[XLINK_WIRE_HOPS_OFFSET] == 4U);
    m.destination = 12;
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 4, 31, bytes, size) == XLINK_DENIED);
    CHECK(xlink_runtime_ingress(rt, 9, 3, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 3, 1, &work) == XLINK_OK && a.count == 1U &&
          a.next_hop == 31U);
    m.hops = 1;
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 9, 3, bytes, size) == XLINK_TIMEOUT);
    const xlink_route_t learned = {.first = 12,
                                   .last = 12,
                                   .interface_id = 9,
                                   .next_hop = 52,
                                   .metric = 3};
    CHECK(xlink_runtime_learn(rt, &learned, 10, 2) == XLINK_OK);
    m.hops = 2;
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 4, 1, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 11, 2, &work) == XLINK_OK && b.count == 2U &&
          b.next_hop == 52U);
    uint32_t delay;
    CHECK(xlink_runtime_deadline(rt, 11, &delay) && delay == 1U);
    CHECK(xlink_runtime_poll(rt, 12, 0, &work) == XLINK_OK);
    CHECK(xlink_runtime_ingress(rt, 9, 1, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 12, 1, &work) == XLINK_OK && a.count == 2U &&
          a.next_hop == 31U);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}

static void multicast_tree(void) {
    storage_t memory;
    const uint16_t group = 0x8123;
    capture_t a = {0}, b = {0}, one = {0}, two = {0}, new_node = {0};
    const xlink_interface_t ports[] = {
        {.id = 4, .max_packet = 64, .transmit = sent, .context = &a},
        {.id = 5, .max_packet = 64, .transmit = sent, .context = &b}};
    const xlink_node_config_t nodes[] = {{.id = 7,
                                          .session = 1,
                                          .receive = received,
                                          .context = &one,
                                          .groups = &group,
                                          .group_count = 1},
                                         {.id = 8,
                                          .session = 1,
                                          .receive = received,
                                          .context = &two,
                                          .groups = &group,
                                          .group_count = 1}};
    const xlink_route_t routes[] = {
        {.first = group, .last = group, .interface_id = 4, .next_hop = 41},
        {.first = group, .last = group, .interface_id = 5, .next_hop = 42}};
    const xlink_queue_class_t q = {.packet_size = 64, .count = 2};
    const xlink_runtime_config_t cfg = {.routes = routes,
                                        .route_count = 2,
                                        .interfaces = ports,
                                        .interface_count = 2,
                                        .nodes = nodes,
                                        .node_count = 2,
                                        .node_capacity = 3,
                                        .queues = &q,
                                        .queue_class_count = 1,
                                        .forward = true,
                                        .group_history = 2,
                                        .group_lifetime_ms = 100};
    xlink_runtime_t* rt = setup(&memory, &cfg);
    xlink_msg_t m = make_message(3, group, 11);
    m.sequence = 8;
    uint8_t bytes[64];
    size_t work, size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 4, 88, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_ingress(rt, 5, 32, bytes, size) == XLINK_DUPLICATE);
    const xlink_node_config_t extra = {.id = 9,
                                       .session = 1,
                                       .receive = received,
                                       .context = &new_node,
                                       .groups = &group,
                                       .group_count = 1};
    CHECK(xlink_runtime_add_node(rt, &extra) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 0, 1, &work) == XLINK_OK &&
          one.count + two.count == 1U && a.count + b.count == 0U);
    CHECK(xlink_runtime_poll(rt, 0, 8, &work) == XLINK_OK && work == 2U);
    CHECK(a.count == 0U && b.count == 1U && new_node.count == 0U &&
          b.message.hops == 3U);
    m.sequence = 9;
    m.hops = 1;
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 5, 32, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 4, 8, &work) == XLINK_OK && work == 3U &&
          new_node.count == 1U && b.count == 1U);
    m.sequence = 10;
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 5, 32, bytes, size) == XLINK_BUSY);
    CHECK(xlink_runtime_poll(rt, 100, 0, &work) == XLINK_OK);
    CHECK(xlink_runtime_ingress(rt, 5, 32, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}
#endif

#if XLINK_HAS_SECURITY
/** \brief           Endpoint adapter probe verifies runtime ownership across
 *                   provider calls. Crypto vectors are exercised by
 * test_security. */
typedef struct {
    unsigned opened;
    uint8_t plain[4];
    capture_t sink;
} protected_node_t;

static xlink_status_t
accept_protected(void* context, const xlink_msg_t* message, uint32_t now) {
    protected_node_t* endpoint = context;
    CHECK((message->flags & XLINK_F_SECURE) != 0U);
    return received(&endpoint->sink, message, now);
}

static xlink_status_t open_probe(void* context, const xlink_msg_t* message,
                                 xlink_msg_t* plain) {
    protected_node_t* state = context;
    if (++state->opened != 1U) {
        return XLINK_DUPLICATE;
    }
    CHECK((message->flags & XLINK_F_SECURE) != 0U &&
          message->payload_len == 17U);
    state->plain[0] = 17;
    *plain = *message;
    plain->payload = state->plain;
    plain->payload_len = 1;
    plain->extensions = NULL;
    plain->extensions_len = 0;
    return XLINK_OK;
}

static void verified_backpressure(void) {
    protected_node_t endpoint = {.sink = {.busy = 1}};
    capture_t driver = {0};
    storage_t memory;
    const xlink_node_config_t node = {.id = 2,
                                      .session = 1,
                                      .receive = accept_protected,
                                      .context = &endpoint,
                                      .require_security = true,
                                      .open = open_probe,
                                      .seal = open_probe,
                                      .security_context = &endpoint};
    const xlink_interface_t iface = {
        .id = 5, .max_packet = 96, .transmit = sent, .context = &driver};
    const xlink_queue_class_t q = {.packet_size = 96, .count = 2};
    const xlink_runtime_config_t cfg = {.nodes = &node,
                                        .node_count = 1,
                                        .interfaces = &iface,
                                        .interface_count = 1,
                                        .queues = &q,
                                        .queue_class_count = 1};
    xlink_runtime_t* rt = setup(&memory, &cfg);
    uint8_t bytes[96], cipher[17] = {0},
                       extension[14] = {XLINK_EXT_SECURITY, 12};
    xlink_msg_t m = make_message(1, 2, 7);
    size_t size = encode(&m, bytes, sizeof(bytes)), work;
    CHECK(xlink_runtime_ingress(rt, 5, 9, bytes, size) == XLINK_DENIED);
    m.flags = XLINK_F_SECURE;
    m.payload = cipher;
    m.payload_len = sizeof(cipher);
    m.extensions = extension;
    m.extensions_len = sizeof(extension);
    size = encode(&m, bytes, sizeof(bytes));
    CHECK(xlink_runtime_ingress(rt, 5, 9, bytes, size) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 0, 1, &work) == XLINK_BUSY &&
          endpoint.opened == 1U);
    endpoint.plain[0] = 99;
    CHECK(xlink_runtime_poll(rt, 1, 1, &work) == XLINK_OK &&
          endpoint.opened == 1U);
    CHECK(endpoint.sink.count == 1U && endpoint.sink.payload[0] == 17U);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}
#endif

#if XLINK_HAS_ROUTING
static void learned_replacement(void) {
    capture_t a = {0}, b = {0};
    storage_t memory;
    const xlink_node_config_t node = {
        .id = 2, .session = 1, .receive = received, .context = &a};
    const xlink_interface_t ifaces[] = {
        {.id = 1, .max_packet = 64, .transmit = sent, .context = &a},
        {.id = 2, .max_packet = 64, .transmit = sent, .context = &b}};
    const xlink_route_t fixed = {
        .first = 0, .last = 0, .interface_id = 1, .next_hop = 10};
    xlink_route_t learned[] = {{.first = 77,
                                .last = 77,
                                .interface_id = 2,
                                .next_hop = 31,
                                .metric = 2},
                               {.first = 77,
                                .last = 77,
                                .interface_id = 1,
                                .next_hop = 81,
                                .metric = 9}};
    const xlink_queue_class_t q = {.packet_size = 64, .count = 2};
    const xlink_runtime_config_t cfg = {.nodes = &node,
                                        .node_count = 1,
                                        .routes = &fixed,
                                        .route_count = 1,
                                        .interfaces = ifaces,
                                        .interface_count = 2,
                                        .queues = &q,
                                        .queue_class_count = 1,
                                        .learned_capacity = 2};
    xlink_runtime_t* rt = setup(&memory, &cfg);
    CHECK(xlink_runtime_replace_learned(rt, learned, 2, 100, 20) == XLINK_OK);
    learned[0].interface_id = 7;
    CHECK(xlink_runtime_replace_learned(rt, learned, 2, 100, 30) ==
          XLINK_INVALID);
    CHECK(xlink_runtime_replace_learned(rt, learned, 3, 100, 30) ==
          XLINK_NO_SPACE);
    size_t work;
    xlink_msg_t m = make_message(2, 77, 5);
    CHECK(xlink_runtime_send(rt, &m) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 100, 2, &work) == XLINK_OK &&
          b.next_hop == 31U);
    CHECK(xlink_runtime_send(rt, &m) == XLINK_OK);
    CHECK(xlink_runtime_interface_set_up(rt, 2, false) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 101, 2, &work) == XLINK_OK &&
          a.next_hop == 81U);
    CHECK(xlink_runtime_replace_learned(rt, NULL, 0, 102, 0) == XLINK_OK);
    CHECK(xlink_runtime_send(rt, &m) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, 102, 2, &work) == XLINK_OK &&
          a.next_hop == 10U);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}
#endif

static void configuration_bounds(void) {
    storage_t memory;
    capture_t c = {0};
    const xlink_queue_class_t q = {.packet_size = 64, .count = 2};
    xlink_runtime_config_t cfg = {.queues = &q, .queue_class_count = SIZE_MAX};
    size_t size = 992U, align = 43U;
    CHECK(xlink_runtime_requirements(&cfg, &size, &align) == XLINK_INVALID);
    CHECK(size == 992U && align == 43U);
    cfg.queue_class_count = 1;
    xlink_node_config_t n = {
        .id = 2, .session = 1, .receive = received, .context = &c};
    const xlink_interface_t iface = {
        .id = 3, .max_packet = 128, .transmit = sent, .context = &c};
    const xlink_route_t route = {.first = 8, .last = 8, .interface_id = 3};
    cfg.nodes = &n;
    cfg.node_count = 1;
    cfg.node_capacity = 2;
    cfg.routes = &route;
    cfg.route_count = 1;
    cfg.interfaces = &iface;
    cfg.interface_count = 1;
    xlink_runtime_config_t* overlapping = (xlink_runtime_config_t*)memory.bytes;
    *overlapping = cfg;
    xlink_runtime_t* rt = NULL;
    CHECK(xlink_runtime_init(overlapping, memory.bytes, sizeof(memory.bytes),
                             &rt) == XLINK_INVALID &&
          rt == NULL);
    rt = setup(&memory, &cfg);
    xlink_msg_t m = make_message(2, 8, 4);
    CHECK(xlink_runtime_send(rt, &m) == XLINK_OK);
    n.id = 8;
    CHECK(xlink_runtime_add_node(rt, &n) == XLINK_BUSY);
    size_t work;
    CHECK(xlink_runtime_poll(rt, 1, 1, &work) == XLINK_OK && c.count == 1U);
    CHECK(xlink_runtime_add_node(rt, &n) == XLINK_OK);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}

#if SIZE_MAX > UINT16_MAX
static xlink_status_t accept_long(void* context, const xlink_msg_t* m,
                                  uint32_t now) {
    (void)context;
    (void)now;
    CHECK(m->payload_len == UINT16_MAX && m->payload[UINT16_MAX - 1U] == 42);
    return XLINK_OK;
}

static void maximum_payload(void) {
    static union {
        max_align_t alignment;
        uint8_t bytes[70000];
    } memory;

    static uint8_t payload[UINT16_MAX];
    payload[UINT16_MAX - 1U] = 42;
    const xlink_queue_class_t q = {.packet_size = UINT32_C(65600), .count = 1};
    const xlink_node_config_t nodes[] = {
        {.id = 1, .session = 1, .receive = accept_long},
        {.id = 2, .session = 1, .receive = accept_long}};
    const xlink_runtime_config_t cfg = {
        .nodes = nodes, .node_count = 2, .queues = &q, .queue_class_count = 1};
    xlink_runtime_t* rt;
    CHECK(xlink_runtime_init(&cfg, memory.bytes, sizeof(memory.bytes), &rt) ==
          XLINK_OK);
    xlink_msg_t m = make_message(1, 2, 2);
    m.payload = payload;
    m.payload_len = UINT16_MAX;
    CHECK(xlink_runtime_send(rt, &m) == XLINK_OK);
    size_t work;
    CHECK(xlink_runtime_poll(rt, 0, 1, &work) == XLINK_OK && work == 1U);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}
#endif

static void admission_clock(void) {
    storage_t memory;
    capture_t sink = {0};
    const xlink_node_config_t nodes[] = {
        {.id = 1, .session = 1, .receive = received, .context = &sink},
        {.id = 2, .session = 1, .receive = received, .context = &sink}};
    const xlink_queue_class_t q = {.packet_size = 64, .count = 2};
    const xlink_runtime_config_t c = {.nodes = nodes,
                                      .node_count = 2,
                                      .queues = &q,
                                      .queue_class_count = 1,
                                      .queue_lifetime_ms = 15,
                                      .group_history = 1,
                                      .group_lifetime_ms = 19};
    xlink_runtime_t* rt = setup(&memory, &c);
    xlink_msg_t msg = make_message(1, 2, 6);
    size_t work;
    CHECK(xlink_runtime_send(rt, &msg) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, UINT32_C(0x90000001), 1, &work) == XLINK_OK &&
          sink.count == 1U);
    CHECK(xlink_runtime_send(rt, &msg) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, UINT32_C(0x90008000), 1, &work) == XLINK_OK &&
          sink.count == 2U);
    msg.destination = XLINK_BROADCAST;
    CHECK(xlink_runtime_send(rt, &msg) == XLINK_OK);
    CHECK(xlink_runtime_poll(rt, UINT32_C(0x90020000), 0, &work) == XLINK_OK);
    CHECK(xlink_runtime_send(rt, &msg) == XLINK_DUPLICATE);
    CHECK(xlink_runtime_poll(rt, UINT32_C(0x9002000f), 2, &work) ==
              XLINK_TIMEOUT &&
          sink.count == 2U);
    CHECK(xlink_runtime_poll(rt, UINT32_C(0x90020013), 0, &work) == XLINK_OK);
    CHECK(xlink_runtime_send(rt, &msg) == XLINK_OK);
    CHECK(xlink_runtime_destroy(rt) == XLINK_OK);
}

int main(void) {
    admission_clock();
    configuration_bounds();
#if SIZE_MAX > UINT16_MAX
    maximum_payload();
#endif
    local_dispatch();
    qos_and_storage();
    callback_reply();
    interface_admission();
#if XLINK_HAS_ROUTING
    route_and_forward();
    multicast_tree();
    learned_replacement();
#endif
#if XLINK_HAS_SECURITY
    verified_backpressure();
#endif
    return 0;
}
