/**
 * \file            capacity.c
 * \brief           Measure per-feature workspace costs on the configured host
 * ABI \author          X-Gen Lab \version         1.0.0 \date 2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/messaging.h>
#include <xlink/runtime.h>
#include <xlink/security.h>
#include <xlink/wire.h>

/** \brief           Sizing requires a valid binding but never calls the driver.
 */
static xlink_status_t transmit(void* context, uint32_t next_hop,
                               const uint8_t* packet, size_t size,
                               uint8_t priority) {
    (void)context;
    (void)next_hop;
    (void)packet;
    (void)size;
    (void)priority;
    return XLINK_UNSUPPORTED;
}

static void print_row(const char* label, size_t bytes, size_t base,
                      size_t align) {
    printf("%-31s %7zu %7zu %6zu\n", label, bytes, bytes - base, align);
}

/** \brief           Each row changes one resource of the same runtime. */
static bool measure_runtime(void) {
    static const struct {
        const char* label;
        uint16_t nodes, ports, small, large, learned, groups;
    } cases[] = {
        {"runtime baseline", 1, 1, 1, 1, 0, 0},
        {"  node_capacity 1 -> 2", 2, 1, 1, 1, 0, 0},
        {"  interfaces 1 -> 2", 1, 2, 1, 1, 0, 0},
        {"  64-byte slots 1 -> 2", 1, 1, 2, 1, 0, 0},
        {"  256-byte slots 1 -> 2", 1, 1, 1, 2, 0, 0},
        {"  learned routes 0 -> 1", 1, 1, 1, 1, 1, 0},
        {"  group history 0 -> 1", 1, 1, 1, 1, 0, 1},
    };

    const xlink_node_config_t node = {
        .id = 1, .session = 1, .receive = xlink_messaging_receive};
    const xlink_interface_t ports[] = {
        {.id = 0, .max_packet = 256, .transmit = transmit},
        {.id = 1, .max_packet = 256, .transmit = transmit}};
    const xlink_route_t route = {
        .first = 2, .last = 2, .interface_id = 0, .next_hop = 2};
    size_t base = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const xlink_queue_class_t queues[] = {
            {.packet_size = 64, .count = cases[i].small},
            {.packet_size = 256, .count = cases[i].large}};
        const xlink_runtime_config_t config = {
            .nodes = &node,
            .node_count = 1,
            .node_capacity = cases[i].nodes,
            .interfaces = ports,
            .interface_count = cases[i].ports,
            .routes = &route,
            .route_count = 1,
            .queues = queues,
            .queue_class_count = 2,
            .forward = true,
            .learned_capacity = cases[i].learned,
            .group_history = cases[i].groups,
            .group_lifetime_ms = cases[i].groups == 0U ? 0U : 1000U};
        size_t bytes, alignment;
        if (xlink_runtime_requirements(&config, &bytes, &alignment) !=
            XLINK_OK) {
            return false;
        }
        if (i == 0U) {
            base = bytes;
        }
        print_row(cases[i].label, bytes, base, alignment);
    }
    return true;
}

/** \brief           Retained payload and result storage scale by their slot
 * counts. */
static bool measure_delivery(void) {
    static const struct {
        const char* label;
        uint16_t pending, payload, history, reply, peers;
    } cases[] = {
        {"messaging baseline", 2, 32, 2, 16, 1},
        {"  pending_count 2 -> 3", 3, 32, 2, 16, 1},
        {"  max_payload 32 -> 64", 2, 64, 2, 16, 1},
        {"  history_count 2 -> 3", 2, 32, 3, 16, 1},
        {"  max_reply 16 -> 32", 2, 32, 2, 32, 1},
        {"  peer_count 1 -> 2", 2, 32, 2, 16, 2},
    };

    size_t base = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const xlink_messaging_config_t config = {
            .node = 1,
            .session = 1,
            .emit = xlink_messaging_emit_runtime,
            .pending_count = cases[i].pending,
            .max_payload = cases[i].payload,
            .history_count = cases[i].history,
            .max_reply = cases[i].reply,
            .peer_count = cases[i].peers,
            .retry_ms = 50,
            .timeout_ms = 500,
            .history_ms = 1000,
            .max_attempts = 3};
        size_t bytes, alignment;
        if (xlink_messaging_requirements(&config, &bytes, &alignment) !=
            XLINK_OK) {
            return false;
        }
        if (i == 0U) {
            base = bytes;
        }
        print_row(cases[i].label, bytes, base, alignment);
    }
    return true;
}

/** \brief           Security uses typed caller storage, separate from both
 * workspaces. */
static void print_security(void) {
    const size_t mtu = 256;
    const size_t tx = mtu - XLINK_WIRE_CRC_SIZE;
    const size_t rx = tx - XLINK_AEAD_TAG_SIZE;
    const size_t state = sizeof(xlink_security_state_t);
    const size_t one_peer = sizeof(xlink_security_t) + state + tx + rx;
    const size_t alignment =
        _Alignof(xlink_security_t) > _Alignof(xlink_security_state_t)
            ? _Alignof(xlink_security_t)
            : _Alignof(xlink_security_state_t);
    print_row("security RAM, 1 peer", one_peer, one_peer, alignment);
    print_row("  trusted peers 1 -> 2", one_peer + state, one_peer, alignment);
    printf("Security context %zu, TX scratch %zu, RX scratch %zu, "
           "mutable state/peer %zu, provisioned const/peer %zu bytes\n",
           sizeof(xlink_security_t), tx, rx, state,
           sizeof(xlink_security_peer_t));
    printf(
        "  RX highest counter and replay bitmap use %zu bytes of that state\n",
        sizeof(((xlink_security_state_t*)0)->rx_high) +
            sizeof(((xlink_security_state_t*)0)->rx_seen));
}

int main(void) {
    printf("Profile %s, pointer width %zu bytes\n", XLINK_PROFILE_NAME,
           sizeof(void*));
    puts("Case                            Bytes   Delta  Align");
    if (!measure_runtime() || !measure_delivery()) {
        return 1;
    }
    print_security();
    return 0;
}
