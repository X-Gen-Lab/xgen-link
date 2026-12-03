/**
 * \file            runtime_internal.h
 * \brief           Private runtime ownership and routing state
 * \author          X-Gen Lab
 */
#ifndef XLINK_RUNTIME_INTERNAL_H
#define XLINK_RUNTIME_INTERNAL_H

#include <stdint.h>
#include <xlink/config.h>
#include <xlink/runtime.h>
#include <xlink/wire.h>

#define XLINK_SLOT_END UINT16_MAX

/** \brief           Generation excludes newly registered nodes from old group
 * work. */
typedef struct {
    xlink_node_config_t config;
    uint32_t born;
    uint16_t queued;
} xlink_runtime_node_t;

/** \brief           One size-class packet, retained from admission to last use.
 */
typedef struct {
    uint8_t* storage;
    size_t capacity;
    size_t length;
    xlink_msg_t message;
    size_t node_cursor;
    size_t route_cursor;
    uint32_t previous_hop;
    uint32_t generation;
    uint32_t retry_at;
    uint32_t expires_at;
    uint16_t next;
    uint8_t ingress;
    uint8_t egress;
    bool used;
    bool feedback_only;
    bool deferred;
    bool timestamp_pending;
    bool opened;
} xlink_slot_t;

typedef struct {
    xlink_route_t route;
    uint32_t expiry;
} xlink_learned_route_t;

typedef struct {
    uint32_t session;
    uint32_t expiry;
    uint16_t source;
    uint16_t destination;
    uint16_t port;
    uint16_t sequence;
    uint8_t type;
    bool timestamp_pending;
} xlink_group_record_t;

struct xlink_runtime {
    const xlink_interface_t* interfaces;
    bool* interface_up;
    const xlink_route_t* routes;
    xlink_runtime_node_t* nodes;
    xlink_slot_t* slots;
    xlink_learned_route_t* learned;
    xlink_group_record_t* groups;
    size_t interface_count;
    size_t route_count;
    size_t node_capacity;
    size_t learned_capacity;
    size_t group_capacity;
    uint32_t group_lifetime;
    uint32_t queue_lifetime;
    uint32_t generation;
    uint32_t now_ms;
    xlink_runtime_stats_t stats;
    uint16_t slot_count;
    uint16_t reserved_urgent;
    uint16_t reserved_feedback;
    uint16_t head;
    uint16_t tail;
    uint8_t priority_burst;
    uint8_t consecutive;
    bool forward;
    bool polling;
    bool protected_call;
    bool live;
};

static inline bool xlink_due(uint32_t now, uint32_t when) {
    return (uint32_t)(now - when) < UINT32_C(0x80000000);
}

const xlink_interface_t*
xlink_route_interface(const xlink_interface_t* interfaces, size_t count,
                      uint8_t id);
bool xlink_route_up(const xlink_runtime_t* runtime, uint8_t id);
bool xlink_route_valid(const xlink_route_t* route,
                       const xlink_interface_t* interfaces, size_t count);
const xlink_route_t* xlink_route_lookup(const xlink_runtime_t* runtime,
                                        uint16_t destination);
void xlink_count_event(uint32_t* count);
void xlink_record_traffic(xlink_traffic_stats_t* stats, bool tx, size_t size);
xlink_runtime_node_t* xlink_node_by_id(xlink_runtime_t* runtime, uint16_t id);
void xlink_release_slot(xlink_runtime_t* runtime, uint16_t index,
                        uint16_t previous);
bool xlink_group_member(const xlink_runtime_node_t* node, uint16_t group);
bool xlink_group_route(const xlink_runtime_t* runtime,
                       const xlink_route_t* route, const xlink_msg_t* message,
                       uint8_t ingress);
void xlink_copy_message(xlink_slot_t* slot, const xlink_msg_t* message);
bool xlink_port_has_room(const xlink_runtime_t* runtime, uint8_t id,
                         const xlink_slot_t* exclude);
#endif /* XLINK_RUNTIME_INTERNAL_H */
