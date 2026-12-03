/**
 * \file            tiny_endpoint.c
 * \brief           Bounded responder for a host, ATmega328P or Cortex-M0
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/wire.h>
#include <xlink/xlink.h>
#if defined(__AVR__)
#include <avr/io.h>
#elif !defined(XLINK_SEMIHOST)
#include <stdio.h>
#endif

#ifndef XLINK_LEAF_RUNTIME_BYTES
#define XLINK_LEAF_RUNTIME_BYTES 1024
#endif
#ifndef XLINK_LEAF_MESSAGING_BYTES
#define XLINK_LEAF_MESSAGING_BYTES 768
#endif

_Alignas(uint64_t) static uint8_t s_network[XLINK_LEAF_RUNTIME_BYTES];
_Alignas(uint64_t) static uint8_t s_delivery[XLINK_LEAF_MESSAGING_BYTES];
static size_t s_runtime_required, s_messaging_required;
static unsigned s_handled, s_responses;

/* Captured canonical REQUEST from an independently encoded host packet. */
static const uint8_t s_request[] = {0x12, 0x0a, 0x04, 0x12, 0x01, 0x00, 0x14,
                                    0x00, 0x20, 0x01, 0x07, 0x00, 0x31, 0x00,
                                    0x00, 0x00, 0x04, 0x00, 0x70, 0x69, 0x6e,
                                    0x67, 0x5b, 0xb9, 0xf7, 0x36};

static xlink_status_t echo(void* context, const xlink_msg_t* msg,
                           uint8_t* reply, size_t capacity, size_t* length) {
    (void)context;
    if (msg->payload_len != 4 || capacity < 4 ||
        memcmp(msg->payload, "ping", 4) != 0) {
        return XLINK_INVALID;
    }
    memcpy(reply, "pong", 4);
    *length = 4;
    ++s_handled;
    return XLINK_OK;
}

static xlink_status_t transmit(void* context, uint32_t neighbor,
                               const uint8_t* bytes, size_t size,
                               uint8_t priority) {
    (void)context;
    (void)priority;
    xlink_msg_t msg;
    uint32_t session;
    uint16_t sequence;
    if (neighbor != 1 || xlink_wire_decode(bytes, size, &msg) != XLINK_OK ||
        msg.source != 20 || msg.destination != 1 ||
        xlink_wire_get_reference(&msg, &session, &sequence) != XLINK_OK ||
        session != 0x31 || sequence != 7) {
        return XLINK_INVALID;
    }
    if (msg.type == XLINK_RESPONSE) {
        if (msg.payload_len != 4 || memcmp(msg.payload, "pong", 4) != 0) {
            return XLINK_INVALID;
        }
        ++s_responses;
    }
    return XLINK_OK;
}

static bool exercise(void) {
    const xlink_queue_class_t queues[] = {{.packet_size = 64, .count = 2}};
    const xlink_interface_t iface = {
        .id = 0, .max_packet = 64, .transmit = transmit};
    const xlink_route_t route = {
        .first = 1, .last = 1, .interface_id = 0, .next_hop = 1};
    const xlink_runtime_config_t c = {.interfaces = &iface,
                                      .interface_count = 1,
                                      .routes = &route,
                                      .route_count = 1,
                                      .node_capacity = 1,
                                      .queues = queues,
                                      .queue_class_count = 1};
    size_t alignment;
    xlink_runtime_t* runtime;
    if (xlink_runtime_requirements(&c, &s_runtime_required, &alignment) !=
            XLINK_OK ||
        xlink_runtime_init(&c, s_network, sizeof(s_network), &runtime) !=
            XLINK_OK) {
        return false;
    }
    const xlink_service_entry_t service = {.port = 0x120, .handle = echo};
    const xlink_messaging_config_t m = {.node = 20,
                                        .session = 17,
                                        .emit = xlink_messaging_emit_runtime,
                                        .emit_context = runtime,
                                        .history_count = 1,
                                        .peer_count = 1,
                                        .max_payload = 8,
                                        .max_reply = 8,
                                        .stop_and_wait = true,
                                        .history_ms = 1000,
                                        .services = &service,
                                        .service_count = 1};
    xlink_messenger_t* engine;
    if (xlink_messaging_requirements(&m, &s_messaging_required, &alignment) !=
            XLINK_OK ||
        xlink_messaging_init(&m, s_delivery, sizeof(s_delivery), &engine) !=
            XLINK_OK) {
        return false;
    }
    const xlink_node_config_t node = {.id = m.node,
                                      .session = m.session,
                                      .receive = xlink_messaging_receive,
                                      .context = engine};
    xlink_executor_t owner;
    bool ok = xlink_runtime_add_node(runtime, &node) == XLINK_OK &&
              xlink_executor_init(&owner, runtime, &engine, 1) == XLINK_OK;
    /* The first response is lost outside the responder. The same request
     * should replay the response without executing the service again. */
    for (uint32_t i = 0; ok && i < 2; ++i) {
        size_t used;
        ok = xlink_runtime_ingress(runtime, 0, 1, s_request,
                                   sizeof(s_request)) == XLINK_OK &&
             xlink_executor_step(&owner, 10U + i, 16, &used) == XLINK_OK;
    }
    (void)xlink_runtime_destroy(runtime);
    (void)xlink_messaging_destroy(engine);
    return ok && s_handled == 1 && s_responses == 2;
}

#if defined(__AVR__) || defined(XLINK_SEMIHOST)
#if defined(XLINK_SEMIHOST)
extern void xlink_console_put(char ch);
#else
static void xlink_console_put(char ch) {
    while ((UCSR0A & (1U << UDRE0)) == 0) {
    }
    UDR0 = (uint8_t)ch;
}
#endif
static void write_text(const char* s) {
    while (*s != '\0') {
        xlink_console_put(*s++);
    }
}

static void write_size(size_t n) {
    char digits[3 * sizeof(size_t) + 1];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (count) {
        xlink_console_put(digits[--count]);
    }
}
#endif

int main(void) {
#ifdef __AVR__
    UBRR0L = 8;
    UCSR0B = (1U << TXEN0);
    UCSR0C = (1U << UCSZ01) | (1U << UCSZ00);
#endif
    bool ok = exercise();
#if defined(__AVR__) || defined(XLINK_SEMIHOST)
    write_text("runtime=");
    write_size(s_runtime_required);
    write_text(" messaging=");
    write_size(s_messaging_required);
    write_text(ok ? " XLINK PASS\n" : " XLINK FAIL\n");
#else
    printf("runtime=%u messaging=%u %s\n", (unsigned)s_runtime_required,
           (unsigned)s_messaging_required, ok ? "XLINK PASS" : "XLINK FAIL");
#endif
    return ok ? 0 : 1;
}
