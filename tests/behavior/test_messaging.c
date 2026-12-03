/**
 * \file            test_messaging.c
 * \brief           Delivery and RPC contracts under loss, backpressure and
 * restart \author          X-Gen Lab \version         1.0.0 \date 2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/config.h>
#include <xlink/messaging.h>
#include <xlink/runtime.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_msg_t packet;
    uint8_t extensions[64];
    uint8_t payload[96];
    xlink_status_t emit_status;
    size_t sent;
    size_t executed;
    size_t accepted;
    size_t completed;
    xlink_status_t result;
    uint8_t last;
    bool blocked;
    xlink_messenger_t* query_during_emit;
} fixture_t;

static xlink_status_t emit(void* context, const xlink_msg_t* packet) {
    fixture_t* fixture = context;
    if (fixture->query_during_emit != NULL) {
        uint32_t remaining = UINT32_MAX;
        CHECK(xlink_messaging_remaining_sequences(fixture->query_during_emit,
                                                  &remaining) == XLINK_BUSY);
        CHECK(remaining == UINT32_MAX);
    }
    if (fixture->emit_status != XLINK_OK) {
        return fixture->emit_status;
    }
    CHECK(packet->payload_len <= sizeof(fixture->payload));
    CHECK(packet->extensions_len <= sizeof(fixture->extensions));
    fixture->packet = *packet;
    if (packet->payload_len != 0U) {
        memcpy(fixture->payload, packet->payload, packet->payload_len);
    }
    if (packet->extensions_len != 0U) {
        memcpy(fixture->extensions, packet->extensions, packet->extensions_len);
    }
    fixture->packet.payload = fixture->payload;
    fixture->packet.extensions = fixture->extensions;
    ++fixture->sent;
    return XLINK_OK;
}

static xlink_status_t method(void* context, const xlink_msg_t* request,
                             uint8_t* reply, size_t capacity, size_t* size) {
    fixture_t* fixture = context;
    if (fixture->blocked) {
        return XLINK_BUSY;
    }
    if (request->port == 36U) {
        return XLINK_DENIED;
    }
    CHECK(capacity >= 1U);
    CHECK(request->payload_len == 1U);
    reply[0] = ++fixture->last;
    *size = 1U;
    ++fixture->executed;
    return XLINK_OK;
}

static xlink_status_t accept(void* context, const xlink_msg_t* message,
                             uint32_t now_ms) {
    fixture_t* fixture = context;
    (void)now_ms;
    if (fixture->blocked) {
        return XLINK_BUSY;
    }
    fixture->last = message->payload_len > 0U ? message->payload[0] : 0U;
    ++fixture->accepted;
    return XLINK_OK;
}

static void complete(void* context, xlink_status_t result,
                     const xlink_msg_t* response) {
    fixture_t* fixture = context;
    ++fixture->completed;
    fixture->result = result;
    if (response != NULL && response->payload_len != 0U) {
        fixture->last = response->payload[0];
    }
}

static xlink_messaging_config_t config(fixture_t* f, uint16_t node) {
    xlink_messaging_config_t c = {0};
    c.node = node;
    c.session = node * 10U;
    c.emit = emit;
    c.emit_context = f;
    c.pending_count = 2U;
    c.history_count = 2U;
    c.peer_count = 2U;
    c.max_payload = 32U;
    c.max_reply = 16U;
    c.retry_ms = 10U;
    c.timeout_ms = 40U;
    c.history_ms = 70U;
    c.max_attempts = 3U;
    c.default_service = method;
    c.default_service_context = f;
    c.on_message = accept;
    c.message_context = f;
    return c;
}

static xlink_messenger_t* start(const xlink_messaging_config_t* c,
                                void** storage) {
    size_t size, alignment;
    xlink_messenger_t* messenger = NULL;
    CHECK(xlink_messaging_requirements(c, &size, &alignment) == XLINK_OK);
    *storage = malloc(size);
    CHECK(*storage != NULL);
    CHECK(xlink_messaging_init(c, *storage, size - 1U, &messenger) ==
          XLINK_NO_SPACE);
    CHECK(messenger == NULL);
    CHECK(xlink_messaging_init(c, *storage, size, &messenger) == XLINK_OK);
    return messenger;
}

static void rpc_contract(void) {
    fixture_t a = {0}, b = {0};
    xlink_messaging_config_t ca = config(&a, 1U), cb = config(&b, 2U);
    void* wa;
    void* wb;
    xlink_messenger_t* client = start(&ca, &wa);
    xlink_messenger_t* server = start(&cb, &wb);
    uint8_t payload = 5U;
    uint16_t ticket = 777U;
    xlink_send_options_t opts = XLINK_SEND_OPTIONS_INIT;
    opts.context = &a;
    opts.complete = complete;
    opts.secure = true;

    a.emit_status = XLINK_BUSY;
    CHECK(xlink_request_async(client, 2U, 35U, &payload, 1U, &opts, 0U,
                              &ticket) == XLINK_BUSY);
    CHECK(ticket == 777U);
    a.emit_status = XLINK_OK;
    CHECK(xlink_request_async(client, 2U, 35U, &payload, 1U, &opts, 0U,
                              &ticket) == XLINK_OK);
    payload = 77U;
    CHECK(ticket == 0U && a.packet.type == XLINK_REQUEST && a.payload[0] == 5U);
    b.blocked = true;
    CHECK(xlink_messaging_receive(server, &a.packet, 1U) == XLINK_BUSY);
    CHECK(b.sent == 0U);
    b.blocked = false;
    CHECK(xlink_messaging_receive(server, &a.packet, 2U) == XLINK_OK);
    CHECK(b.executed == 1U && b.sent == 1U && b.packet.type == XLINK_RESPONSE);

    uint32_t delay = 0U;
    CHECK(xlink_messaging_deadline(client, 4U, &delay) && delay == 6U);
    size_t used = 99U;
    CHECK(xlink_messaging_poll(client, 10U, 1U, &used) == XLINK_OK &&
          used == 1U && a.packet.sequence == ticket && a.payload[0] == 5U);
    CHECK(xlink_messaging_receive(server, &a.packet, 11U) == XLINK_OK);
    CHECK(b.executed == 1U && b.sent == 2U && b.payload[0] == 1U);
    xlink_msg_t stale = b.packet;
    stale.flags &= (uint8_t)~XLINK_F_SECURE;
    CHECK(xlink_messaging_receive(client, &stale, 12U) == XLINK_DENIED);
    stale = b.packet;
    stale.port++;
    CHECK(xlink_messaging_receive(client, &stale, 12U) == XLINK_NOT_FOUND);
    CHECK(a.completed == 0U);
    CHECK(xlink_messaging_receive(client, &b.packet, 13U) == XLINK_OK);
    CHECK(a.completed == 1U && a.result == XLINK_OK && a.last == 1U);
    CHECK(xlink_messaging_receive(client, &b.packet, 13U) == XLINK_NOT_FOUND);
    CHECK(a.completed == 1U);
    CHECK(xlink_request_async(client, 2U, 36U, &payload, 1U, &opts, 15U,
                              NULL) == XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 16U) == XLINK_OK);
    CHECK(xlink_messaging_receive(client, &b.packet, 17U) == XLINK_OK);
    CHECK(a.completed == 2U && a.result == XLINK_DENIED);
    xlink_msg_t restarted = a.packet;
    restarted.session++;
    CHECK(xlink_messaging_receive(server, &restarted, 18U) == XLINK_DENIED);
    CHECK(xlink_messaging_bind_peer(server, 1U, restarted.session) == XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 19U) == XLINK_DENIED);
    CHECK(xlink_messaging_receive(server, &restarted, 20U) == XLINK_OK);
    xlink_msg_t announcement = restarted;
    announcement.type = XLINK_DATA;
    announcement.flags = 0U;
    announcement.session++;
    CHECK(xlink_messaging_receive(server, &announcement, 21U) == XLINK_OK);
    CHECK(xlink_messaging_destroy(client) == XLINK_OK);
    CHECK(xlink_messaging_destroy(server) == XLINK_OK);
    free(wa);
    free(wb);
}

static void send_and_feedback(void) {
    fixture_t a = {0}, b = {0};
    xlink_messaging_config_t ca = config(&a, 1), cb = config(&b, 2);
    void* wa;
    void* wb;
    xlink_messenger_t* client = start(&ca, &wa);
    xlink_messenger_t* server = start(&cb, &wb);
    xlink_send_options_t opts = XLINK_SEND_OPTIONS_INIT;
    opts.reliable = true;
    opts.complete = complete;
    opts.context = &a;
    size_t used;
    uint16_t ticket = 0;
    uint8_t value = 9U;
    CHECK(xlink_messaging_send(client, XLINK_BROADCAST, 10, &value, 1, &opts, 0,
                               NULL) == XLINK_INVALID);
    CHECK(xlink_messaging_send(client, 2, 10, &value, 1, &opts, 0, &ticket) ==
          XLINK_OK);
    b.emit_status = XLINK_BUSY;
    CHECK(xlink_messaging_receive(server, &a.packet, 0) == XLINK_OK);
    CHECK(b.accepted == 1U && b.sent == 0U);
    b.emit_status = XLINK_OK;
    CHECK(xlink_messaging_poll(server, 1, 1, &used) == XLINK_OK && used == 1);
    CHECK(b.packet.type == XLINK_ACK && b.packet.payload_len == 0U);
    CHECK(xlink_messaging_receive(server, &a.packet, 2) == XLINK_OK);
    CHECK(b.accepted == 1U);
    CHECK(xlink_messaging_receive(client, &b.packet, 2) == XLINK_OK);
    CHECK(a.completed == 1U && a.result == XLINK_OK);
    CHECK(xlink_messaging_send(client, 2, 10, &value, 1, &opts, UINT32_MAX - 5U,
                               &ticket) == XLINK_OK);
    uint32_t delay;
    CHECK(xlink_messaging_deadline(client, 3, &delay) && delay == 1U);
    a.emit_status = XLINK_BUSY;
    CHECK(xlink_messaging_poll(client, 4, 1, &used) == XLINK_OK && used == 1);
    CHECK(xlink_messaging_poll(client, 34, 1, &used) == XLINK_OK && used == 1);
    CHECK(a.completed == 2 && a.result == XLINK_TIMEOUT);
    a.emit_status = XLINK_OK;
    CHECK(xlink_messaging_send(client, 2, 10, &value, 1, &opts, 35, &ticket) ==
          XLINK_OK);
    CHECK(xlink_messaging_cancel(client, ticket) == XLINK_OK);
    CHECK(a.completed == 3 && a.result == XLINK_CANCELLED);
    CHECK(xlink_messaging_cancel(client, ticket) == XLINK_NOT_FOUND);
    CHECK(xlink_messaging_destroy(client) == XLINK_OK);
    CHECK(xlink_messaging_destroy(server) == XLINK_OK);
    free(wa);
    free(wb);
}

static void budgets_and_replay(void) {
    fixture_t a = {0}, b = {0};
    xlink_messaging_config_t ca = config(&a, 1), cb = config(&b, 2);
    cb.history_count = 1;
    cb.stop_and_wait = true;
    ca.peer_count = 1;
    void* wa;
    void* wb;
    xlink_messenger_t* client = start(&ca, &wa);
    xlink_messenger_t* server = start(&cb, &wb);
    uint8_t value = 17;
    CHECK(xlink_messaging_bind_peer(client, 2, cb.session) == XLINK_OK);
    CHECK(xlink_messaging_limit_peer(client, 2, 1, 1) == XLINK_OK);
    CHECK(xlink_request_async(client, 2, 35, &value, 2, NULL, 0, NULL) ==
          XLINK_NO_SPACE);
    CHECK(xlink_request_async(client, 2, 35, &value, 1, NULL, 0, NULL) ==
          XLINK_OK);
    CHECK(xlink_request_async(client, 2, 35, &value, 1, NULL, 0, NULL) ==
          XLINK_BUSY);
    CHECK(xlink_request_async(client, 3, 35, &value, 1, NULL, 0, NULL) ==
          XLINK_NO_SPACE);
    CHECK(xlink_messaging_bind_peer(client, 2, 4000) == XLINK_BUSY);
    CHECK(xlink_messaging_close_peer(client, 2) == XLINK_BUSY);
    CHECK(xlink_messaging_limit_peer(client, 2, 0, 0) == XLINK_BUSY);
    CHECK(xlink_messaging_receive(server, &a.packet, 1) == XLINK_OK);
    CHECK(xlink_messaging_receive(client, &b.packet, 2) == XLINK_OK);
    xlink_msg_t original = a.packet;
    CHECK(xlink_request_async(client, 2, 35, &value, 1, NULL, 3, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 4) == XLINK_OK);
    CHECK(xlink_messaging_receive(client, &b.packet, 5) == XLINK_OK);
    CHECK(b.executed == 2);
    CHECK(xlink_messaging_receive(server, &original, 6) == XLINK_DUPLICATE);
    CHECK(xlink_messaging_receive(server, &a.packet, 99) == XLINK_DUPLICATE);
    CHECK(b.executed == 2);
    CHECK(xlink_messaging_close_peer(client, 2) == XLINK_OK);
    /* Reusing the slot for another remote must not inherit payload limits. */
    uint8_t large[2] = {1, 2};
    CHECK(xlink_request_async(client, 3, 35, large, 2, NULL, 100, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_cancel(client, a.packet.sequence) == XLINK_OK);
    CHECK(xlink_request_async(client, 4, 35, large, 2, NULL, 101, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_destroy(client) == XLINK_OK);
    CHECK(xlink_messaging_destroy(server) == XLINK_OK);
    free(wa);
    free(wb);
}

static void freshness_and_optional_modes(void) {
    fixture_t a = {0}, b = {0};
    xlink_messaging_config_t ca = config(&a, 1), cb = config(&b, 2);
    xlink_subscription_t sub = {.source = 1,
                                .port = 1200,
                                .type = XLINK_DATA,
                                .latest_only = true,
                                .max_age_ms = 25,
                                .receive = accept,
                                .context = &b};
    cb.subscriptions = &sub;
    cb.subscription_count = 1;
    void* wa;
    void* wb;
    xlink_messenger_t* client = start(&ca, &wa);
    xlink_messenger_t* server = start(&cb, &wb);
    xlink_send_options_t o = XLINK_SEND_OPTIONS_INIT;
    uint8_t v = 1U;
    CHECK(xlink_messaging_send(client, 2, 1200, &v, 1, &o, 100, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 101) == XLINK_TIMEOUT);
    o.timestamp = true;
    CHECK(xlink_messaging_send(client, 2, 1200, &v, 1, &o, 102, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 112) == XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 113) == XLINK_DUPLICATE);
    CHECK(xlink_messaging_send(client, 2, 1200, &v, 1, &o, 115, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 141) == XLINK_TIMEOUT);
    CHECK(b.accepted == 1);
#if XLINK_HAS_PUBSUB
    CHECK(xlink_publish(client, XLINK_GROUP_MIN, 900, &v, 1, NULL, 150, NULL) ==
          XLINK_OK);
    CHECK(xlink_messaging_receive(server, &a.packet, 151) == XLINK_OK);
    CHECK(b.accepted == 2);
#else
    CHECK(xlink_publish(client, XLINK_GROUP_MIN, 900, &v, 1, NULL, 150, NULL) ==
          XLINK_UNSUPPORTED);
#endif
#if XLINK_HAS_STREAM
    CHECK(xlink_stream_write(client, 2, 800, UINT32_MAX, &v, 1, NULL, 155,
                             NULL) == XLINK_INVALID);
    CHECK(xlink_stream_write(client, 2, 800, 4096, &v, 1, NULL, 155, NULL) ==
          XLINK_OK);
    uint32_t offset;
    size_t size;
    const uint8_t* data;
    CHECK(xlink_stream_read(&a.packet, &offset, &data, &size) == XLINK_OK);
    CHECK(offset == 4096 && size == 1 && *data == v);
    CHECK(xlink_messaging_receive(server, &a.packet, 156) == XLINK_OK);
    CHECK(xlink_messaging_receive(client, &b.packet, 157) == XLINK_OK);
#else
    CHECK(xlink_stream_write(client, 2, 800, 4096, &v, 1, NULL, 155, NULL) ==
          XLINK_UNSUPPORTED);
#endif
    CHECK(xlink_messaging_destroy(client) == XLINK_OK);
    CHECK(xlink_messaging_destroy(server) == XLINK_OK);
    free(wa);
    free(wb);
}

static void local_rpc_contract(void) {
    fixture_t a = {0}, b = {0};
    const xlink_queue_class_t queues[] = {{.packet_size = 80, .count = 4}};
    xlink_runtime_config_t topology = {.node_capacity = 2,
                                       .queues = queues,
                                       .queue_class_count = 1,
                                       .reserved_feedback = 1};
    size_t bytes, alignment;
    CHECK(xlink_runtime_requirements(&topology, &bytes, &alignment) ==
          XLINK_OK);
    void* workspace = malloc(bytes);
    CHECK(workspace != NULL);
    xlink_runtime_t* runtime;
    CHECK(xlink_runtime_init(&topology, workspace, bytes, &runtime) ==
          XLINK_OK);
    xlink_messaging_config_t ca = config(&a, 10), cb = config(&b, 11);
    ca.emit = cb.emit = xlink_messaging_emit_runtime;
    ca.emit_context = cb.emit_context = runtime;
    void* wa;
    void* wb;
    xlink_messenger_t* client = start(&ca, &wa);
    xlink_messenger_t* server = start(&cb, &wb);
    const xlink_node_config_t na = {.id = ca.node,
                                    .session = ca.session,
                                    .receive = xlink_messaging_receive,
                                    .context = client};
    const xlink_node_config_t nb = {.id = cb.node,
                                    .session = cb.session,
                                    .receive = xlink_messaging_receive,
                                    .context = server};
    CHECK(xlink_runtime_add_node(runtime, &na) == XLINK_OK);
    CHECK(xlink_runtime_add_node(runtime, &nb) == XLINK_OK);
    xlink_send_options_t o = XLINK_SEND_OPTIONS_INIT;
    o.complete = complete;
    o.context = &a;
    uint8_t request = 7;
    CHECK(xlink_request_async(client, cb.node, 35, &request, 1, &o, 0, NULL) ==
          XLINK_OK);
    CHECK(a.completed == 0 && b.executed == 0);
    size_t used = 0U;
    for (unsigned step = 0; step < 4U && a.completed == 0U; ++step) {
        CHECK(xlink_runtime_poll(runtime, step, 1U, &used) == XLINK_OK);
        CHECK(used == 1U);
    }
    CHECK(a.completed == 1 && a.result == XLINK_OK && b.executed == 1);
    xlink_messaging_stats_t stats = {0};
#if XLINK_PROFILE_LEVEL >= 2
    CHECK(xlink_messaging_stats(client, &stats) == XLINK_OK);
    CHECK(stats.submitted == 1U && stats.pending == 0U &&
          stats.high_watermark == 1U && stats.received == 1U);
#else
    CHECK(xlink_messaging_stats(client, &stats) == XLINK_UNSUPPORTED);
#endif
    CHECK(xlink_runtime_destroy(runtime) == XLINK_OK);
    CHECK(xlink_messaging_destroy(client) == XLINK_OK);
    CHECK(xlink_messaging_destroy(server) == XLINK_OK);
    free(wa);
    free(wb);
    free(workspace);
}

static void sequence_exhaustion(void) {
    fixture_t f = {0};
    xlink_messaging_config_t c = config(&f, 1);
    c.history_count = 3U;
    void* workspace;
    xlink_messenger_t* m = start(&c, &workspace);
    uint32_t remaining = UINT32_MAX;
    CHECK(xlink_messaging_remaining_sequences(NULL, &remaining) ==
          XLINK_INVALID);
    CHECK(remaining == UINT32_MAX);
    CHECK(xlink_messaging_remaining_sequences(m, NULL) == XLINK_INVALID);
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_OK);
    CHECK(remaining == UINT32_C(65536));
    uint16_t last = 0U;
    for (uint32_t i = 0U; i < UINT16_MAX - 1U; ++i) {
        CHECK(xlink_messaging_send(m, 2, 35, NULL, 0, NULL, i, &last) ==
              XLINK_OK);
        CHECK(last == i);
    }
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_OK);
    CHECK(remaining == 2U);
    xlink_msg_t remote = {.source = 2,
                          .destination = 1,
                          .session = 20,
                          .port = 35,
                          .type = XLINK_DATA,
                          .flags = XLINK_F_RELIABLE};
    /* A rejected send leaves the output ticket and capacity untouched. */
    f.emit_status = XLINK_BUSY;
    f.query_during_emit = m;
    CHECK(xlink_messaging_send(m, 2, 35, NULL, 0, NULL, 0, &last) ==
          XLINK_BUSY);
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_OK);
    CHECK(remaining == 2U);
    /* Acceptance reserves an ACK even when its first enqueue is deferred. */
    CHECK(xlink_messaging_receive(m, &remote, 0U) == XLINK_OK);
    CHECK(f.accepted == 1U && f.packet.sequence == last);
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_OK);
    CHECK(remaining == 1U);
    size_t used = 0U;
    f.emit_status = XLINK_OK;
    CHECK(xlink_messaging_poll(m, 1U, 1U, &used) == XLINK_OK && used == 1U);
    CHECK(f.packet.type == XLINK_ACK && f.packet.sequence == UINT16_MAX - 1U);
    uint8_t data = 7U;
    remote.type = XLINK_REQUEST;
    remote.sequence++;
    remote.payload = &data;
    remote.payload_len = 1U;
    f.blocked = true;
    CHECK(xlink_messaging_receive(m, &remote, 2U) == XLINK_BUSY);
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_OK);
    CHECK(remaining == 1U && f.executed == 0U);
    f.blocked = false;
    CHECK(xlink_messaging_receive(m, &remote, 3U) == XLINK_OK);
    CHECK(f.packet.type == XLINK_RESPONSE && f.packet.sequence == UINT16_MAX);
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_OK);
    CHECK(remaining == 0U && last == UINT16_MAX - 2U);
    CHECK(xlink_messaging_receive(m, &remote, 4U) == XLINK_OK);
    CHECK(f.executed == 1U && f.packet.sequence == UINT16_MAX);
    CHECK(xlink_messaging_send(m, 2, 35, NULL, 0, NULL, 5U, &last) ==
          XLINK_EXHAUSTED);
    remote.sequence++;
    CHECK(xlink_messaging_receive(m, &remote, 6U) == XLINK_EXHAUSTED);
    CHECK(f.executed == 1U && f.accepted == 1U && last == UINT16_MAX - 2U);
    CHECK(xlink_messaging_destroy(m) == XLINK_OK);
    remaining = UINT32_MAX;
    CHECK(xlink_messaging_remaining_sequences(m, &remaining) == XLINK_INVALID);
    CHECK(remaining == UINT32_MAX);
    free(workspace);
}

int main(void) {
    rpc_contract();
    send_and_feedback();
    budgets_and_replay();
    freshness_and_optional_modes();
    sequence_exhaustion();
    local_rpc_contract();
    return EXIT_SUCCESS;
}
