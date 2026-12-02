/**
 * \file            test_control_load.c
 * \brief           End-to-end control freshness under bounded background load
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/messaging.h>
#include <xlink/runtime.h>
#include <xlink/wire.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);         \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

enum { LOGGER = 1, BULK, CONTROLLER, ACTUATOR };

enum { LOG_PORT = 40, BULK_PORT, CONTROL_PORT };

enum {
    BULK_0 = 10,
    LOG_1,
    LOG_2,
    BULK_1,
    CONTROL_1,
    CONTROL_2,
    CONTROL_3,
    CONTROL_4
};

enum { LOG_BYTES = 48, BULK_BYTES = 96, MTU = 128 };

typedef struct {
    uint8_t frame[MTU];
    size_t length;
    uint32_t tick;
    uint32_t completes_at;
} link_t;

typedef struct {
    uint8_t applied[4];
    uint32_t at[4];
    size_t controls;
    size_t background;
} actuator_t;

typedef union {
    max_align_t alignment;
    uint8_t bytes[512];
} node_storage_t;

/* The physical slot owns the complete encoded frame until the next tick. */
static xlink_status_t transmit(void* context, uint32_t hop, const uint8_t* p,
                               size_t size, uint8_t priority) {
    link_t* link = context;
    if (link->length != 0U) {
        return XLINK_BUSY;
    }
    CHECK(hop == ACTUATOR && size <= sizeof(link->frame));
    CHECK(priority == 1U || priority == 7U);
    memcpy(link->frame, p, size);
    link->length = size;
    link->completes_at = link->tick + 1U;
    return XLINK_OK;
}

static xlink_status_t apply_control(void* context, const xlink_msg_t* m,
                                    uint32_t now) {
    actuator_t* actuator = context;
    CHECK(m->source == CONTROLLER && m->port == CONTROL_PORT);
    CHECK(m->payload_len == 1U && actuator->controls < 4U);
    actuator->applied[actuator->controls] = m->payload[0];
    actuator->at[actuator->controls++] = now;
    return XLINK_OK;
}

static xlink_status_t consume_background(void* context, const xlink_msg_t* m,
                                         uint32_t now) {
    (void)now;
    CHECK((m->source == LOGGER && m->port == LOG_PORT &&
           m->payload_len == LOG_BYTES) ||
          (m->source == BULK && m->port == BULK_PORT &&
           m->payload_len == BULK_BYTES));
    ++((actuator_t*)context)->background;
    return XLINK_OK;
}

static xlink_messenger_t* add_node(xlink_runtime_t* runtime,
                                   node_storage_t* storage, uint16_t id,
                                   const xlink_subscription_t* control,
                                   actuator_t* actuator) {
    const xlink_messaging_config_t config = {
        .node = id,
        .session = id,
        .emit = xlink_messaging_emit_runtime,
        .emit_context = runtime,
        .max_payload = BULK_BYTES,
        .peer_count = control != NULL ? 1U : 0U,
        .subscriptions = control,
        .subscription_count = control != NULL ? 1U : 0U,
        .on_message = actuator != NULL ? consume_background : NULL,
        .message_context = actuator,
    };
    xlink_messenger_t* messenger;
    CHECK(xlink_messaging_init(&config, storage->bytes, sizeof(storage->bytes),
                               &messenger) == XLINK_OK);
    const xlink_node_config_t node = {.id = id,
                                      .session = id,
                                      .max_queued = id == LOGGER ? 2U : 0U,
                                      .receive = xlink_messaging_receive,
                                      .context = messenger};
    CHECK(xlink_runtime_add_node(runtime, &node) == XLINK_OK);
    return messenger;
}

static xlink_status_t background(xlink_messenger_t* source, uint16_t port,
                                 uint8_t marker) {
    uint8_t block[BULK_BYTES] = {0};
    block[0] = marker;
    const xlink_send_options_t options = {.priority = 7, .hops = 1};
    return xlink_messaging_send(source, ACTUATOR, port, block,
                                port == LOG_PORT ? LOG_BYTES : BULK_BYTES,
                                &options, 0U, NULL);
}

static void control(xlink_messenger_t* source, uint8_t marker, uint32_t now) {
    const xlink_send_options_t options = {
        .priority = 1, .hops = 1, .timestamp = true};
    CHECK(xlink_messaging_send(source, ACTUATOR, CONTROL_PORT, &marker, 1U,
                               &options, now, NULL) == XLINK_OK);
}

static void poll_one(xlink_runtime_t* runtime, uint32_t now,
                     xlink_status_t expected, size_t work) {
    size_t used;
    CHECK(xlink_runtime_poll(runtime, now, 1U, &used) == expected);
    CHECK(used == work);
}

static void complete(link_t* link, xlink_runtime_t* receiver, uint32_t now,
                     uint8_t marker, xlink_status_t expected) {
    xlink_msg_t wire;
    CHECK(now == link->completes_at && link->length != 0U);
    CHECK(xlink_wire_decode(link->frame, link->length, &wire) == XLINK_OK);
    CHECK(wire.payload_len != 0U && wire.payload[0] == marker);
    CHECK(xlink_runtime_ingress(receiver, 0U, 1U, link->frame, link->length) ==
          XLINK_OK);
    link->tick = now;
    link->length = 0U;
    poll_one(receiver, now, expected, 1U);
}

int main(void) {
    _Alignas(max_align_t) uint8_t tx_storage[4096], rx_storage[1024];
    node_storage_t node_storage[4];
    link_t link = {0};
    const xlink_interface_t iface = {
        .id = 0, .max_packet = MTU, .transmit = transmit, .context = &link};
    const xlink_route_t route = {.first = ACTUATOR,
                                 .last = ACTUATOR,
                                 .interface_id = 0,
                                 .next_hop = ACTUATOR};
    const xlink_queue_class_t tx_queue = {.packet_size = MTU, .count = 5};
    const xlink_queue_class_t rx_queue = {.packet_size = MTU, .count = 1};
    const xlink_runtime_config_t tx_config = {.node_capacity = 3,
                                              .interfaces = &iface,
                                              .interface_count = 1,
                                              .routes = &route,
                                              .route_count = 1,
                                              .queues = &tx_queue,
                                              .queue_class_count = 1,
                                              .reserved_urgent = 2,
                                              .priority_burst = 3};
    const xlink_runtime_config_t rx_config = {.node_capacity = 1,
                                              .interfaces = &iface,
                                              .interface_count = 1,
                                              .queues = &rx_queue,
                                              .queue_class_count = 1};
    xlink_runtime_t *tx, *rx;
    CHECK(xlink_runtime_init(&tx_config, tx_storage, sizeof(tx_storage), &tx) ==
          XLINK_OK);
    CHECK(xlink_runtime_init(&rx_config, rx_storage, sizeof(rx_storage), &rx) ==
          XLINK_OK);
    actuator_t actuator = {0};
    const xlink_subscription_t subscription = {.source = CONTROLLER,
                                               .port = CONTROL_PORT,
                                               .type = XLINK_DATA,
                                               .latest_only = true,
                                               .max_age_ms = 3,
                                               .receive = apply_control,
                                               .context = &actuator};
    xlink_messenger_t* log = add_node(tx, node_storage, LOGGER, NULL, NULL);
    xlink_messenger_t* bulk = add_node(tx, node_storage + 1, BULK, NULL, NULL);
    xlink_messenger_t* ctl =
        add_node(tx, node_storage + 2, CONTROLLER, NULL, NULL);
    xlink_messenger_t* endpoint =
        add_node(rx, node_storage + 3, ACTUATOR, &subscription, &actuator);

    CHECK(background(bulk, BULK_PORT, BULK_0) == XLINK_OK);
    poll_one(tx, 0, XLINK_OK, 1);
    CHECK(background(log, LOG_PORT, LOG_1) == XLINK_OK);
    CHECK(background(log, LOG_PORT, LOG_2) == XLINK_OK);
    /* The logger's third send hits its own quota with one ordinary slot free.
     */
    CHECK(background(log, LOG_PORT, LOG_2) == XLINK_BUSY);
    CHECK(background(bulk, BULK_PORT, BULK_1) == XLINK_OK);
    CHECK(background(bulk, BULK_PORT, BULK_1) == XLINK_BUSY);
    control(ctl, CONTROL_1, 0);
    control(ctl, CONTROL_2, 0);

    /* An occupied link finishes the bulk frame. Each subsequent tick grants
     * the transmitter one attempt and the receiver one application dispatch. */
    complete(&link, rx, 1, BULK_0, XLINK_OK);
    poll_one(tx, 1, XLINK_OK, 1);
    control(ctl, CONTROL_3, 1);
    complete(&link, rx, 2, CONTROL_1, XLINK_OK);
    poll_one(tx, 2, XLINK_OK, 1);
    complete(&link, rx, 3, CONTROL_2, XLINK_OK);
    poll_one(tx, 3, XLINK_OK, 1);
    /* Bulk, control, control used the burst; an older log gets the fourth
     * opportunity while CONTROL_3 is ready. Its timestamp still ages in queue.
     */
    complete(&link, rx, 4, LOG_1, XLINK_OK);
    poll_one(tx, 4, XLINK_OK, 1);
    complete(&link, rx, 5, CONTROL_3, XLINK_TIMEOUT);
    CHECK(actuator.controls == 2U && actuator.applied[0] == CONTROL_1 &&
          actuator.at[0] == 2U && actuator.applied[1] == CONTROL_2 &&
          actuator.at[1] == 3U);
    control(ctl, CONTROL_4, 5);
    poll_one(tx, 5, XLINK_OK, 1);
    complete(&link, rx, 6, CONTROL_4, XLINK_OK);
    CHECK(actuator.controls == 3U && actuator.applied[2] == CONTROL_4 &&
          actuator.at[2] == 6U);
    poll_one(tx, 6, XLINK_OK, 1);
    complete(&link, rx, 7, LOG_2, XLINK_OK);
    poll_one(tx, 7, XLINK_OK, 1);
    complete(&link, rx, 8, BULK_1, XLINK_OK);
    poll_one(tx, 8, XLINK_OK, 0);
    CHECK(actuator.background == 4U);

    xlink_runtime_stats_t stats;
    CHECK(xlink_runtime_stats(tx, &stats) == XLINK_OK &&
          stats.high_watermark == 5U && stats.backpressure == 2U &&
          stats.transmitted == 8U && stats.queued == 0U);
    CHECK(xlink_runtime_stats(rx, &stats) == XLINK_OK && stats.received == 8U &&
          stats.delivered == 7U && stats.dropped == 1U && stats.queued == 0U);
    CHECK(xlink_runtime_destroy(tx) == XLINK_OK);
    CHECK(xlink_runtime_destroy(rx) == XLINK_OK);
    CHECK(xlink_messaging_destroy(log) == XLINK_OK);
    CHECK(xlink_messaging_destroy(bulk) == XLINK_OK);
    CHECK(xlink_messaging_destroy(ctl) == XLINK_OK);
    CHECK(xlink_messaging_destroy(endpoint) == XLINK_OK);
    return 0;
}
