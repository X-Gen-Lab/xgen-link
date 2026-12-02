/**
 * \file            dispatch.c
 * \brief           Budgeted QoS scheduling, local delivery and transit handoff
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "runtime_internal.h"

static xlink_status_t deliver(xlink_runtime_t* runtime, xlink_slot_t* slot,
                              const xlink_node_config_t* target) {
    if (target->max_packet != 0U && slot->length > target->max_packet) {
        return XLINK_NO_SPACE;
    }
    if (target->require_security &&
        (slot->message.flags & XLINK_F_SECURE) == 0U) {
        return XLINK_DENIED;
    }
#if XLINK_HAS_SECURITY
    if (!slot->opened && (slot->message.flags & XLINK_F_SECURE) != 0U) {
        if (target->open == NULL) {
            return XLINK_DENIED;
        }
        xlink_msg_t plain;
        runtime->protected_call = true;
        const xlink_status_t status =
            target->open(target->security_context, &slot->message, &plain);
        runtime->protected_call = false;
        if (status != XLINK_OK) {
            return status;
        }
        if (plain.source != slot->message.source ||
            plain.destination != slot->message.destination ||
            plain.session != slot->message.session ||
            plain.sequence != slot->message.sequence ||
            plain.port != slot->message.port ||
            plain.type != slot->message.type ||
            plain.flags != slot->message.flags ||
            plain.priority != slot->message.priority ||
            plain.hops != slot->message.hops ||
            (plain.extensions_len != 0U && plain.extensions == NULL) ||
            (plain.payload_len != 0U && plain.payload == NULL) ||
            plain.extensions_len > slot->capacity ||
            plain.payload_len > slot->capacity - plain.extensions_len) {
            return XLINK_INVALID;
        }
        /* Verification commits replay state. Keep plaintext for application
         * BUSY so a later dispatch never authenticates the same ciphertext
         * again. */
        xlink_copy_message(slot, &plain);
        slot->opened = true;
    }
#else
    if ((slot->message.flags & XLINK_F_SECURE) != 0U) {
        return XLINK_UNSUPPORTED;
    }
#endif
    if (target->authorize != NULL) {
        runtime->protected_call = true;
        bool allowed = target->authorize(target->context, slot->ingress,
                                         slot->previous_hop, &slot->message);
        runtime->protected_call = false;
        if (!allowed) {
            return XLINK_DENIED;
        }
    }
    xlink_status_t status =
        target->receive(target->context, &slot->message, runtime->now_ms);
    if (status == XLINK_OK) {
        xlink_record_traffic(target->stats, false, slot->length);
        xlink_count_event(&runtime->stats.delivered);
    }
    return status;
}

static xlink_status_t transmit(xlink_runtime_t* runtime, xlink_slot_t* slot,
                               const xlink_route_t* route) {
    const xlink_interface_t* iface = xlink_route_interface(
        runtime->interfaces, runtime->interface_count, route->interface_id);
    if (slot->length > iface->max_packet) {
        return XLINK_NO_SPACE;
    }
    if (slot->ingress != XLINK_LOCAL_INTERFACE) {
        /* Forward exactly once even when a BUSY adapter is attempted again. */
        slot->storage[XLINK_WIRE_HOPS_OFFSET] =
            (uint8_t)(slot->message.hops - 1U);
    }
    runtime->protected_call = true;
    xlink_status_t status =
        iface->transmit(iface->context, route->next_hop, slot->storage,
                        slot->length, slot->message.priority);
    runtime->protected_call = false;
    if (status == XLINK_OK) {
        xlink_record_traffic(iface->stats, true, slot->length);
        xlink_count_event(&runtime->stats.transmitted);
        if (slot->ingress != XLINK_LOCAL_INTERFACE) {
            xlink_count_event(&runtime->stats.forwarded);
        }
    }
    return status;
}

static const xlink_node_config_t* next_member(xlink_runtime_t* runtime,
                                              xlink_slot_t* slot) {
    while (slot->node_cursor < runtime->node_capacity) {
        const xlink_runtime_node_t* node = &runtime->nodes[slot->node_cursor];
        if (node->born <= slot->generation &&
            node->config.id != slot->message.source &&
            xlink_group_member(node, slot->message.destination)) {
            return &node->config;
        }
        ++slot->node_cursor;
    }
    return NULL;
}

static const xlink_route_t* next_group_route(xlink_runtime_t* runtime,
                                             xlink_slot_t* slot) {
    while (slot->route_cursor < runtime->route_count) {
        const xlink_route_t* route = &runtime->routes[slot->route_cursor];
        if (xlink_group_route(runtime, route, &slot->message, slot->ingress)) {
            return route;
        }
        ++slot->route_cursor;
    }
    return NULL;
}

/** \brief           A fan-out slot shares one immutable message and spends
 *                   one poll budget unit per local listener or egress handoff.
 */
static xlink_status_t dispatch(xlink_runtime_t* runtime, xlink_slot_t* slot,
                               bool* finished) {
    *finished = true;
    if (slot->message.destination >= XLINK_GROUP_MIN) {
        const xlink_node_config_t* node = next_member(runtime, slot);
        xlink_status_t status = XLINK_OK;
        if (node != NULL) {
            ++slot->node_cursor;
            status = deliver(runtime, slot, node);
        } else {
            const xlink_route_t* route = next_group_route(runtime, slot);
            if (route != NULL) {
                ++slot->route_cursor;
                status = transmit(runtime, slot, route);
            }
        }
        *finished = next_member(runtime, slot) == NULL &&
                    next_group_route(runtime, slot) == NULL;
        return status;
    }
    xlink_status_t status;
    if (slot->egress == XLINK_LOCAL_INTERFACE) {
        const xlink_runtime_node_t* node =
            xlink_node_by_id(runtime, slot->message.destination);
        if (node == NULL || node->born > slot->generation) {
            return XLINK_NOT_FOUND;
        }
        status = deliver(runtime, slot, &node->config);
    } else {
        const xlink_route_t* route =
            xlink_route_lookup(runtime, slot->message.destination);
        if (route == NULL) {
            return XLINK_NOT_FOUND;
        }
        if (slot->ingress == route->interface_id &&
            slot->previous_hop == route->next_hop) {
            return XLINK_DENIED;
        }
        if (slot->egress != route->interface_id &&
            !xlink_port_has_room(runtime, route->interface_id, slot)) {
            status = XLINK_BUSY;
        } else {
            slot->egress = route->interface_id;
            status = transmit(runtime, slot, route);
        }
    }
    if (status == XLINK_BUSY) {
        slot->deferred = true;
        slot->retry_at = runtime->now_ms + 1U;
        *finished = false;
    }
    return status;
}

/** \brief           Prefer low numeric priority, preserving FIFO ties. After
 *                   each priority burst give the oldest ready slot an attempt.
 */
static uint16_t next_ready(xlink_runtime_t* runtime, uint16_t* previous) {
    uint16_t best = XLINK_SLOT_END;
    uint16_t prior = XLINK_SLOT_END;
    uint8_t best_priority = UINT8_MAX;
    for (uint16_t i = runtime->head; i != XLINK_SLOT_END;
         i = runtime->slots[i].next) {
        xlink_slot_t* slot = &runtime->slots[i];
        const bool expired = runtime->queue_lifetime != 0U &&
                             xlink_due(runtime->now_ms, slot->expires_at);
        if (expired ||
            ((!slot->deferred || xlink_due(runtime->now_ms, slot->retry_at)) &&
             slot->message.priority < best_priority)) {
            *previous = prior;
            best = i;
            best_priority = slot->message.priority;
            if (expired || best_priority == 0U ||
                runtime->consecutive >= runtime->priority_burst) {
                break;
            }
        }
        prior = i;
    }
    return best;
}

static void advance_clock(xlink_runtime_t* runtime) {
    /* Submissions between calls have no timestamp. Their first observation
     * starts residency, including after sleep or at a nonzero system epoch. */
    if (runtime->queue_lifetime != 0U) {
        for (uint16_t i = runtime->head; i != XLINK_SLOT_END;
             i = runtime->slots[i].next) {
            xlink_slot_t* slot = &runtime->slots[i];
            if (slot->timestamp_pending) {
                slot->expires_at = runtime->now_ms + runtime->queue_lifetime;
                slot->timestamp_pending = false;
            }
        }
    }
    for (size_t i = 0; i < runtime->group_capacity; ++i) {
        xlink_group_record_t* entry = &runtime->groups[i];
        if (entry->timestamp_pending) {
            entry->expiry = runtime->now_ms + runtime->group_lifetime;
            entry->timestamp_pending = false;
        } else if (entry->source != 0U &&
                   xlink_due(runtime->now_ms, entry->expiry)) {
            entry->source = 0U;
        }
    }
#if XLINK_HAS_ROUTING
    for (size_t i = 0; i < runtime->learned_capacity; ++i) {
        xlink_learned_route_t* route = &runtime->learned[i];
        if (route->route.first != 0U &&
            xlink_due(runtime->now_ms, route->expiry)) {
            route->route.first = 0U;
        }
    }
#endif
}

xlink_status_t xlink_runtime_poll(xlink_runtime_t* runtime, uint32_t now_ms,
                                  size_t budget, size_t* processed) {
    if (runtime == NULL || !runtime->live || processed == NULL) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
    runtime->polling = true;
    runtime->now_ms = now_ms;
    advance_clock(runtime);
    size_t attempts = 0U;
    xlink_status_t first = XLINK_OK;
    while (attempts < budget) {
        uint16_t previous = XLINK_SLOT_END;
        uint16_t index = next_ready(runtime, &previous);
        if (index == XLINK_SLOT_END) {
            break;
        }
        xlink_slot_t* slot = &runtime->slots[index];
        bool finished = true;
        xlink_status_t status = XLINK_TIMEOUT;
        if (runtime->queue_lifetime == 0U ||
            !xlink_due(now_ms, slot->expires_at)) {
            status = dispatch(runtime, slot, &finished);
        }
        if (runtime->consecutive == runtime->priority_burst) {
            runtime->consecutive = 0U;
        } else {
            ++runtime->consecutive;
        }
        if (finished) {
            xlink_release_slot(runtime, index, previous);
        }
        if (status == XLINK_BUSY) {
            xlink_count_event(&runtime->stats.backpressure);
        } else if (status != XLINK_OK) {
            xlink_count_event(&runtime->stats.dropped);
        }
        if (first == XLINK_OK || (first == XLINK_BUSY && status != XLINK_OK)) {
            first = status;
        }
        ++attempts;
    }
    runtime->polling = false;
    *processed = attempts;
    return first;
}

static void include_deadline(uint32_t now, uint32_t deadline, uint32_t* delay,
                             bool* found) {
    uint32_t remaining = xlink_due(now, deadline) ? 0U : deadline - now;
    if (!*found || remaining < *delay) {
        *delay = remaining;
        *found = true;
    }
}

bool xlink_runtime_deadline(const xlink_runtime_t* runtime, uint32_t now_ms,
                            uint32_t* delay_ms) {
    if (runtime == NULL || !runtime->live || delay_ms == NULL) {
        return false;
    }
    bool found = false;
    uint32_t delay = 0U;
    for (uint16_t i = runtime->head; i != XLINK_SLOT_END;
         i = runtime->slots[i].next) {
        const xlink_slot_t* slot = &runtime->slots[i];
        if (!slot->deferred) {
            *delay_ms = 0U;
            return true;
        }
        include_deadline(now_ms, slot->retry_at, &delay, &found);
        if (runtime->queue_lifetime != 0U) {
            include_deadline(now_ms, slot->expires_at, &delay, &found);
        }
    }
    for (size_t i = 0; i < runtime->group_capacity; ++i) {
        const xlink_group_record_t* entry = &runtime->groups[i];
        if (entry->timestamp_pending) {
            *delay_ms = 0U;
            return true;
        }
        if (entry->source != 0U) {
            include_deadline(now_ms, entry->expiry, &delay, &found);
        }
    }
#if XLINK_HAS_ROUTING
    for (size_t i = 0; i < runtime->learned_capacity; ++i) {
        const xlink_learned_route_t* entry = &runtime->learned[i];
        if (entry->route.first != 0U) {
            include_deadline(now_ms, entry->expiry, &delay, &found);
        }
    }
#endif
    if (found) {
        *delay_ms = delay;
    }
    return found;
}

xlink_status_t xlink_runtime_stats(const xlink_runtime_t* runtime,
                                   xlink_runtime_stats_t* out) {
    if (runtime == NULL || !runtime->live || out == NULL) {
        return XLINK_INVALID;
    }
    *out = runtime->stats;
    return XLINK_OK;
}
