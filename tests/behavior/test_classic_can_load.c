/**
 * \file            test_classic_can_load.c
 * \brief           End-to-end control deadlines on a shared Classic CAN egress
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings.h>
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

enum { CONTROLLER = 1, LOGGER, ACTUATOR };

enum { CONTROL_PORT = 40, BULK_PORT, FAULT_PORT };

enum { CONTROL_PRIORITY = 1, FAULT_PRIORITY = 2, BULK_PRIORITY = 7 };

enum { OBJECT_SIZE = 96, MTU = 128, AGE_LIMIT = 24, STOP_TICK = 130 };

static const uint32_t release_ticks[] = {2, 24, 76};

enum { CONTROLS = sizeof(release_ticks) / sizeof(release_ticks[0]) };

typedef struct {
    uint32_t submitted;
    uint32_t staged;
    uint32_t ingress;
    uint32_t decided;
    xlink_status_t result;
    unsigned applied;
} trace_t;

typedef struct {
    uint32_t now;
    trace_t controls[CONTROLS];
    size_t background_received;
    size_t block_size;
    size_t network_bytes;
    size_t workspaces;
    unsigned frames[8];
    unsigned frames_total;
    unsigned driver_busy;
    unsigned receiver_busy;
    uint32_t object_done;
    uint32_t fault_received;
    uint32_t ack_staged;
    uint32_t ack_completed;
    uint16_t high_watermark;
    uint32_t expired;
} load_t;

typedef struct {
    load_t* load;
    xlink_can_tx_t tx;
    xlink_can_rx_t rx;
    xlink_reassembly_slot_t slot;
    xlink_can_frame_t mailbox;
    uint8_t tx_bytes[MTU], rx_bytes[MTU];
    xlink_runtime_t* runtime;
    xlink_interface_t interface;
    xlink_route_t route;
    _Alignas(max_align_t) uint8_t workspace[2048];
} port_t;

typedef struct {
    load_t* load;
    xlink_messenger_t* messenger;
    _Alignas(max_align_t) uint8_t workspace[512];
} node_t;

static trace_t* control_trace(load_t* load, const xlink_msg_t* msg) {
    CHECK(msg->type == XLINK_DATA && msg->source == CONTROLLER &&
          msg->destination == ACTUATOR && msg->priority == CONTROL_PRIORITY &&
          msg->payload_len == 1U && msg->payload[0] < CONTROLS);
    return &load->controls[msg->payload[0]];
}

/* The simulated controller retains the frame until it wins the bus. */
static xlink_status_t write_frame(void* context,
                                  const xlink_can_frame_t* frame) {
    port_t* port = context;
    CHECK(!frame->fd && frame->size > 0U && frame->size <= 8U &&
          frame->identifier <= UINT32_C(0x1fffffff));
    if (port->mailbox.size != 0U) {
        ++port->load->driver_busy;
        return XLINK_BUSY;
    }
    port->mailbox = *frame;
    return XLINK_OK;
}

static xlink_status_t stage(void* context, uint32_t hop, const uint8_t* packet,
                            size_t size, uint8_t priority) {
    port_t* port = context;
    xlink_status_t status =
        xlink_can_send(&port->tx, hop, packet, size, priority);
    if (status == XLINK_OK) {
        xlink_msg_t msg;
        CHECK(xlink_wire_decode(packet, size, &msg) == XLINK_OK);
        if (msg.port == CONTROL_PORT) {
            trace_t* t = control_trace(port->load, &msg);
            CHECK(t->staged == 0U);
            t->staged = port->load->now;
        } else if (msg.type == XLINK_ACK) {
            CHECK(msg.source == CONTROLLER && msg.port == FAULT_PORT &&
                  priority == FAULT_PRIORITY && port->load->ack_staged == 0U);
            port->load->ack_staged = port->load->now;
        }
    }
    return status;
}

static xlink_status_t ingress(void* context, uint32_t neighbor,
                              const uint8_t* packet, size_t size) {
    port_t* port = context;
    xlink_msg_t msg;
    CHECK(xlink_wire_decode(packet, size, &msg) == XLINK_OK);
    CHECK(xlink_runtime_ingress(port->runtime, 0, neighbor, packet, size) ==
          XLINK_OK);
    if (msg.port == CONTROL_PORT) {
        trace_t* t = control_trace(port->load, &msg);
        CHECK(t->ingress == 0U);
        t->ingress = port->load->now;
    } else if (msg.port == BULK_PORT) {
        CHECK(msg.payload_len == port->load->block_size &&
              size == XLINK_WIRE_HEADER_SIZE + msg.payload_len +
                          XLINK_WIRE_CRC_SIZE);
        port->load->network_bytes += size;
    }
    return XLINK_OK;
}

/* One frame can finish per tick. Among ready mailboxes the lower extended
 * identifier wins. Frame duration, bit stuffing and errors are board inputs. */
static void advance_bus(port_t* a, port_t* b) {
    if (a->mailbox.size == 0U ||
        (b->mailbox.size != 0U &&
         b->mailbox.identifier < a->mailbox.identifier)) {
        port_t* swap = a;
        a = b;
        b = swap;
    }
    if (a->mailbox.size != 0U) {
        ++a->load->frames[a->mailbox.identifier >> 26U];
        ++a->load->frames_total;
        CHECK(xlink_can_input(&b->rx, a->load->now, &a->mailbox, ingress, b) ==
              XLINK_OK);
        a->mailbox.size = 0U;
    }
}

static void open_port(port_t* port, load_t* load, uint16_t station,
                      uint16_t neighbor) {
    static const xlink_queue_class_t queue = {.packet_size = MTU, .count = 5};
    port->load = load;
    CHECK(xlink_can_tx_init(&port->tx, station, 1, 8, port->tx_bytes, MTU,
                            write_frame, port) == XLINK_OK);
    CHECK(xlink_can_rx_init(&port->rx, station, 1, 8, MTU, &port->slot, 1,
                            port->rx_bytes, MTU, STOP_TICK) == XLINK_OK);
    port->interface = (xlink_interface_t){
        .id = 0, .max_packet = MTU, .transmit = stage, .context = port};
    port->route = (xlink_route_t){.interface_id = 0, .next_hop = neighbor};
    const xlink_runtime_config_t config = {.node_capacity = 2,
                                           .interfaces = &port->interface,
                                           .interface_count = 1,
                                           .routes = &port->route,
                                           .route_count = 1,
                                           .queues = &queue,
                                           .queue_class_count = 1,
                                           .reserved_urgent = 1,
                                           .reserved_feedback = 1,
                                           .priority_burst = 8};
    size_t bytes, alignment;
    CHECK(xlink_runtime_requirements(&config, &bytes, &alignment) == XLINK_OK);
    load->workspaces += bytes;
    CHECK(xlink_runtime_init(&config, port->workspace, sizeof(port->workspace),
                             &port->runtime) == XLINK_OK);
}

static xlink_status_t apply(void* context, const xlink_msg_t* msg,
                            uint32_t now) {
    load_t* load = context;
    trace_t* trace = control_trace(load, msg);
    CHECK(now - trace->submitted <= AGE_LIMIT && trace->applied == 0U);
    if (msg->payload[0] == CONTROLS - 1U && load->receiver_busy == 0U) {
        ++load->receiver_busy;
        return XLINK_BUSY;
    }
    ++trace->applied;
    return XLINK_OK;
}

static xlink_status_t consume(void* context, const xlink_msg_t* msg,
                              uint32_t now) {
    load_t* load = context;
    if (msg->port == FAULT_PORT) {
        CHECK(msg->source == ACTUATOR && msg->destination == CONTROLLER &&
              (msg->flags & XLINK_F_RELIABLE) != 0U &&
              load->fault_received == 0U);
        load->fault_received = now;
    } else {
        CHECK(msg->source == LOGGER && msg->destination == ACTUATOR &&
              msg->port == BULK_PORT && msg->payload_len == load->block_size &&
              load->background_received + msg->payload_len <= OBJECT_SIZE);
        for (size_t i = 0; i < msg->payload_len; ++i) {
            CHECK(msg->payload[i] == load->background_received + i);
        }
        load->background_received += msg->payload_len;
        load->object_done = now;
    }
    return XLINK_OK;
}

static xlink_status_t dispatch(void* context, const xlink_msg_t* msg,
                               uint32_t now) {
    node_t* node = context;
    xlink_status_t status = xlink_messaging_receive(node->messenger, msg, now);
    if (msg->port == CONTROL_PORT && status != XLINK_BUSY) {
        trace_t* trace = control_trace(node->load, msg);
        CHECK(trace->decided == 0U);
        trace->decided = now;
        trace->result = status;
    }
    return status;
}

static void add_node(node_t* node, port_t* port, uint16_t id,
                     const xlink_subscription_t* subscription) {
    node->load = port->load;
    const xlink_messaging_config_t config = {
        .node = id,
        .session = id,
        .emit = xlink_messaging_emit_runtime,
        .emit_context = port->runtime,
        .max_payload = OBJECT_SIZE,
        .pending_count = id == ACTUATOR,
        .history_count = id == CONTROLLER,
        .peer_count = id != LOGGER,
        .retry_ms = STOP_TICK,
        .max_attempts = 1,
        .timeout_ms = STOP_TICK,
        .history_ms = STOP_TICK,
        .subscriptions = subscription,
        .subscription_count = subscription != NULL,
        .on_message = consume,
        .message_context = node->load};
    size_t bytes, alignment;
    CHECK(xlink_messaging_requirements(&config, &bytes, &alignment) ==
          XLINK_OK);
    node->load->workspaces += bytes;
    CHECK(xlink_messaging_init(&config, node->workspace,
                               sizeof(node->workspace),
                               &node->messenger) == XLINK_OK);
    const xlink_node_config_t entry = {.id = id,
                                       .session = id,
                                       .max_queued = id == LOGGER ? 1U : 0U,
                                       .receive = dispatch,
                                       .context = node};
    CHECK(xlink_runtime_add_node(port->runtime, &entry) == XLINK_OK);
}

static void complete_fault(void* context, xlink_status_t result,
                           const xlink_msg_t* response) {
    load_t* load = context;
    CHECK(result == XLINK_OK && response == NULL && load->ack_completed == 0U);
    load->ack_completed = load->now;
}

static void poll_port(port_t* port) {
    size_t work;
    xlink_status_t status =
        xlink_runtime_poll(port->runtime, port->load->now, 1, &work);
    CHECK(work <= 1U && (status == XLINK_OK || status == XLINK_BUSY ||
                         status == XLINK_TIMEOUT));
    status = xlink_can_flush(&port->tx, 2);
    CHECK(status == XLINK_OK || status == XLINK_BUSY);
}

static void exercise(load_t* load, size_t block_size) {
    CHECK(block_size != 0U && OBJECT_SIZE % block_size == 0U);
    port_t left = {0}, right = {0};
    node_t control = {0}, logger = {0}, actuator = {0};
    const xlink_subscription_t fresh = {.source = CONTROLLER,
                                        .port = CONTROL_PORT,
                                        .type = XLINK_DATA,
                                        .latest_only = true,
                                        .max_age_ms = AGE_LIMIT,
                                        .receive = apply,
                                        .context = load};
    const xlink_send_options_t bulk = {.priority = BULK_PRIORITY, .hops = 1};
    const xlink_send_options_t target = {
        .priority = CONTROL_PRIORITY, .hops = 1, .timestamp = true};
    const xlink_send_options_t fault = {.priority = FAULT_PRIORITY,
                                        .hops = 1,
                                        .reliable = true,
                                        .complete = complete_fault,
                                        .context = load};
    uint8_t object[OBJECT_SIZE];
    for (size_t i = 0; i < sizeof(object); ++i) {
        object[i] = (uint8_t)i;
    }
    load->block_size = block_size;
    open_port(&left, load, 10, 20);
    open_port(&right, load, 20, 10);
    add_node(&control, &left, CONTROLLER, NULL);
    add_node(&logger, &left, LOGGER, NULL);
    add_node(&actuator, &right, ACTUATOR, &fresh);
    CHECK(xlink_messaging_send(actuator.messenger, CONTROLLER, FAULT_PORT,
                               object, 1, &fault, 0, NULL) == XLINK_OK);
    size_t offset = 0;
    for (uint32_t tick = 0; tick <= STOP_TICK; ++tick) {
        load->now = tick;
        advance_bus(&left, &right);
        if (offset < sizeof(object)) {
            xlink_status_t status = xlink_messaging_send(
                logger.messenger, ACTUATOR, BULK_PORT, object + offset,
                block_size, &bulk, tick, NULL);
            CHECK(status == XLINK_OK || status == XLINK_BUSY);
            if (status == XLINK_OK) {
                offset += block_size;
            }
        }
        for (uint8_t i = 0; i < CONTROLS; ++i) {
            if (tick == release_ticks[i]) {
                CHECK(xlink_messaging_send(control.messenger, ACTUATOR,
                                           CONTROL_PORT, &i, 1, &target, tick,
                                           NULL) == XLINK_OK);
                load->controls[i].submitted = tick;
            }
        }
        poll_port(&left);
        if (tick % 2U == 0U) {
            poll_port(&right);
        }
        size_t work;
        CHECK(xlink_messaging_poll(actuator.messenger, tick, 1, &work) ==
              XLINK_OK);
    }
    xlink_runtime_stats_t tx_stats, rx_stats;
    CHECK(xlink_runtime_stats(left.runtime, &tx_stats) == XLINK_OK);
    CHECK(xlink_runtime_stats(right.runtime, &rx_stats) == XLINK_OK);
    load->high_watermark = tx_stats.high_watermark;
    load->expired = rx_stats.dropped;
    CHECK(tx_stats.dropped == 0U && tx_stats.queued == 0U &&
          rx_stats.queued == 0U && offset == OBJECT_SIZE &&
          load->background_received == OBJECT_SIZE && load->driver_busy > 0U &&
          load->receiver_busy == 1U);
    CHECK(load->fault_received != 0U &&
          load->fault_received <= load->ack_staged &&
          load->ack_staged < load->ack_completed);
    CHECK(xlink_runtime_destroy(left.runtime) == XLINK_OK);
    CHECK(xlink_runtime_destroy(right.runtime) == XLINK_OK);
    CHECK(xlink_messaging_destroy(control.messenger) == XLINK_OK);
    CHECK(xlink_messaging_destroy(logger.messenger) == XLINK_OK);
    CHECK(xlink_messaging_destroy(actuator.messenger) == XLINK_OK);
}

static uint32_t report(const load_t* load) {
    uint32_t max_decision = 0U, max_applied = 0U;
    unsigned applied = 0;
    for (size_t i = 0; i < CONTROLS; ++i) {
        const trace_t* t = &load->controls[i];
        CHECK(t->submitted == release_ticks[i] && t->submitted <= t->staged &&
              t->staged < t->ingress && t->ingress <= t->decided);
        uint32_t age = t->decided - t->submitted;
        CHECK(t->result == (age <= AGE_LIMIT ? XLINK_OK : XLINK_TIMEOUT));
        CHECK(t->applied == (unsigned)(t->result == XLINK_OK));
        if (age > max_decision) {
            max_decision = age;
        }
        if (t->applied && age > max_applied) {
            max_applied = age;
        }
        applied += t->applied;
        printf("block=%zu control=%zu submitted=%" PRIu32 " staged=%" PRIu32
               " ingress=%" PRIu32 " decision=%" PRIu32 " %s\n",
               load->block_size, i, t->submitted, t->staged, t->ingress,
               t->decided, t->applied ? "applied" : "expired");
    }
    CHECK(applied + load->expired == CONTROLS);
    CHECK(load->frames[CONTROL_PRIORITY] == 18U &&
          load->frames[FAULT_PRIORITY] == 11U &&
          load->frames_total == load->frames[BULK_PRIORITY] + 29U);
    printf("block=%zu background=%zu network=%zu background_frames=%u "
           "frames=%u object_done=%" PRIu32 " fault=%" PRIu32 "/%" PRIu32
           "/%" PRIu32 " applied=%u/%u max_decision=%" PRIu32
           " max_applied=%" PRIu32 " tx_high_water=%u workspace=%zu\n",
           load->block_size, load->background_received, load->network_bytes,
           load->frames[BULK_PRIORITY], load->frames_total, load->object_done,
           load->fault_received, load->ack_staged, load->ack_completed, applied,
           (unsigned)CONTROLS, max_decision, max_applied,
           (unsigned)load->high_watermark, load->workspaces);
    return max_decision;
}

int main(void) {
    load_t whole = {0}, split = {0};
    exercise(&whole, OBJECT_SIZE);
    exercise(&split, OBJECT_SIZE / 3U);
    CHECK(whole.network_bytes == 118U && whole.frames[BULK_PRIORITY] == 24U);
    CHECK(split.network_bytes == 162U && split.frames[BULK_PRIORITY] == 33U);
    CHECK(whole.controls[0].result == XLINK_TIMEOUT && whole.expired == 1U);
    CHECK(split.expired == 0U && split.ack_completed < whole.ack_completed);
    CHECK(whole.object_done < split.object_done &&
          whole.workspaces == split.workspaces && whole.high_watermark == 3U &&
          split.high_watermark == 3U);
    CHECK(report(&whole) <= 34U);
    CHECK(report(&split) <= 20U);
    return EXIT_SUCCESS;
}
