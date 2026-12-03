/**
 * \file            admission.c
 * \brief           Packet ownership, resource admission and trusted ingress
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "runtime_internal.h"
#include <string.h>

bool xlink_group_member(const xlink_runtime_node_t* node, uint16_t group) {
    if (node->config.id == 0U) {
        return false;
    }
    if (group == XLINK_BROADCAST) {
        return true;
    }
    for (size_t i = 0; i < node->config.group_count; ++i) {
        if (node->config.groups[i] == group) {
            return true;
        }
    }
    return false;
}

bool xlink_group_route(const xlink_runtime_t* runtime,
                       const xlink_route_t* route, const xlink_msg_t* message,
                       uint8_t ingress) {
    if (message->destination != route->first ||
        ingress == route->interface_id ||
        !xlink_route_up(runtime, route->interface_id)) {
        return false;
    }
    return ingress == XLINK_LOCAL_INTERFACE ||
           (runtime->forward && message->hops > 1U);
}

/** \brief           Check every eligible group leg before committing ownership.
 */
static xlink_status_t group_path(const xlink_runtime_t* runtime,
                                 const xlink_msg_t* message, size_t size,
                                 uint8_t ingress) {
    bool reachable = false;
    for (size_t i = 0; i < runtime->node_capacity; ++i) {
        const xlink_runtime_node_t* node = &runtime->nodes[i];
        if (node->config.id != message->source &&
            xlink_group_member(node, message->destination)) {
            reachable = true;
        }
    }
    for (size_t i = 0; i < runtime->route_count; ++i) {
        const xlink_route_t* route = &runtime->routes[i];
        if (xlink_group_route(runtime, route, message, ingress)) {
            const xlink_interface_t* iface = xlink_route_interface(
                runtime->interfaces, runtime->interface_count,
                route->interface_id);
            if (size > iface->max_packet) {
                return XLINK_NO_SPACE;
            }
            reachable = true;
        }
    }
    return reachable ? XLINK_OK : XLINK_NOT_FOUND;
}

static xlink_status_t unicast_path(xlink_runtime_t* runtime,
                                   const xlink_msg_t* message, size_t size,
                                   uint8_t ingress, uint32_t previous_hop,
                                   const xlink_route_t** route) {
    xlink_runtime_node_t* local =
        xlink_node_by_id(runtime, message->destination);
    if (local != NULL) {
        if (local->config.max_packet != 0U && size > local->config.max_packet) {
            return XLINK_NO_SPACE;
        }
#if !XLINK_HAS_SECURITY
        if ((message->flags & XLINK_F_SECURE) != 0U) {
            return XLINK_UNSUPPORTED;
        }
#endif
        if ((local->config.require_security &&
             (message->flags & XLINK_F_SECURE) == 0U) ||
            ((message->flags & XLINK_F_SECURE) != 0U &&
             local->config.open == NULL)) {
            return XLINK_DENIED;
        }
        *route = NULL;
        return XLINK_OK;
    }
    if (ingress != XLINK_LOCAL_INTERFACE) {
        if (!runtime->forward) {
            return XLINK_NOT_FOUND;
        }
        if (message->hops <= 1U) {
            return XLINK_TIMEOUT;
        }
    }
    const xlink_route_t* selected =
        xlink_route_lookup(runtime, message->destination);
    if (selected == NULL) {
        return XLINK_NOT_FOUND;
    }
    if (ingress == selected->interface_id &&
        previous_hop == selected->next_hop) {
        return XLINK_DENIED;
    }
    const xlink_interface_t* iface = xlink_route_interface(
        runtime->interfaces, runtime->interface_count, selected->interface_id);
    if (size > iface->max_packet) {
        return XLINK_NO_SPACE;
    }
    *route = selected;
    return XLINK_OK;
}

/** \brief           Reserve a history entry only when the packet is committed.
 *                   A full history applies backpressure until an entry expires.
 */
static xlink_status_t group_history(xlink_runtime_t* runtime,
                                    const xlink_msg_t* message,
                                    xlink_group_record_t** result) {
    if (runtime->group_capacity == 0U) {
        return XLINK_OK;
    }
    for (size_t i = 0; i < runtime->group_capacity; ++i) {
        xlink_group_record_t* entry = &runtime->groups[i];
        if (entry->source == 0U ||
            (!entry->timestamp_pending &&
             xlink_due(runtime->now_ms, entry->expiry))) {
            if (*result == NULL) {
                *result = entry;
            }
        } else if (entry->source == message->source &&
                   entry->destination == message->destination &&
                   entry->session == message->session &&
                   entry->sequence == message->sequence &&
                   entry->type == message->type &&
                   entry->port == message->port) {
            xlink_count_event(&runtime->stats.duplicates);
            return XLINK_DUPLICATE;
        }
    }
    return *result == NULL ? XLINK_BUSY : XLINK_OK;
}

static xlink_status_t find_slot(xlink_runtime_t* runtime, size_t size,
                                const xlink_msg_t* message,
                                xlink_slot_t** out) {
    bool fits = false;
    const bool feedback =
        message->type == XLINK_ACK || message->type == XLINK_RESPONSE;
    xlink_slot_t* best = NULL;
    for (size_t i = 0; i < runtime->slot_count; ++i) {
        xlink_slot_t* slot = &runtime->slots[i];
        if (size <= slot->capacity && (feedback || !slot->feedback_only)) {
            fits = true;
            if (!slot->used &&
                (best == NULL || slot->capacity < best->capacity ||
                 (slot->capacity == best->capacity && slot->feedback_only &&
                  !best->feedback_only))) {
                best = slot;
            }
        }
    }
    if (!fits) {
        return XLINK_NO_SPACE;
    }
    uint16_t reserve = 0U;
    if (!feedback) {
        reserve = runtime->reserved_feedback;
        if (message->priority > 1U) {
            reserve += runtime->reserved_urgent;
        }
    }
    if (best == NULL ||
        runtime->slot_count - runtime->stats.queued <= reserve) {
        return XLINK_BUSY;
    }
    *out = best;
    return XLINK_OK;
}

/** \brief           Own plaintext spans without serializing local inter-node
 * I/O. */
void xlink_copy_message(xlink_slot_t* slot, const xlink_msg_t* message) {
    xlink_msg_t owned = *message;
    if (message->extensions_len != 0U) {
        memmove(slot->storage, message->extensions, message->extensions_len);
    }
    if (message->payload_len != 0U) {
        memmove(slot->storage + message->extensions_len, message->payload,
                message->payload_len);
    }
    owned.extensions = message->extensions_len == 0U ? NULL : slot->storage;
    owned.payload = message->payload_len == 0U
                        ? NULL
                        : slot->storage + message->extensions_len;
    slot->message = owned;
}

static void commit_slot(xlink_runtime_t* runtime, xlink_slot_t* slot,
                        uint8_t ingress, uint32_t previous_hop,
                        xlink_group_record_t* record) {
    const uint16_t index = (uint16_t)(slot - runtime->slots);
    slot->ingress = ingress;
    slot->previous_hop = previous_hop;
    slot->generation = runtime->generation;
    slot->expires_at = runtime->now_ms + runtime->queue_lifetime;
    slot->timestamp_pending =
        !runtime->polling && runtime->queue_lifetime != 0U;
    slot->node_cursor = 0U;
    slot->route_cursor = 0U;
    slot->deferred = false;
    slot->opened = false;
    slot->next = XLINK_SLOT_END;
    slot->used = true;
    if (runtime->tail == XLINK_SLOT_END) {
        runtime->head = index;
    } else {
        runtime->slots[runtime->tail].next = index;
    }
    runtime->tail = index;
    ++runtime->stats.queued;
    if (runtime->stats.high_watermark < runtime->stats.queued) {
        runtime->stats.high_watermark = runtime->stats.queued;
    }
    if (record != NULL) {
        const xlink_msg_t* message = &slot->message;
        *record = (xlink_group_record_t){.source = message->source,
                                         .destination = message->destination,
                                         .session = message->session,
                                         .port = message->port,
                                         .sequence = message->sequence,
                                         .type = message->type,
                                         .timestamp_pending = !runtime->polling,
                                         .expiry = runtime->now_ms +
                                                   runtime->group_lifetime};
    }
}

bool xlink_port_has_room(const xlink_runtime_t* runtime, uint8_t id,
                         const xlink_slot_t* exclude) {
    if (id == XLINK_LOCAL_INTERFACE) {
        return true;
    }
    const xlink_interface_t* iface = xlink_route_interface(
        runtime->interfaces, runtime->interface_count, id);
    if (iface->max_queued == 0U) {
        return true;
    }
    uint16_t count = 0U;
    for (uint16_t i = runtime->head; i != XLINK_SLOT_END;
         i = runtime->slots[i].next) {
        const xlink_slot_t* slot = &runtime->slots[i];
        if (slot != exclude && (slot->ingress == id || slot->egress == id) &&
            ++count >= iface->max_queued) {
            return false;
        }
    }
    return true;
}

/** \brief           Ingress CRC and outbound length validation are complete.
 *                   Check all budgets before a security provider consumes a
 * nonce. */
static xlink_status_t admit(xlink_runtime_t* runtime,
                            const xlink_msg_t* message, const uint8_t* received,
                            size_t size, uint8_t ingress, uint32_t previous_hop,
                            xlink_runtime_node_t* source) {
    const bool group = message->destination >= XLINK_GROUP_MIN;
    const xlink_route_t* route = NULL;
    xlink_group_record_t* record = NULL;
    xlink_status_t status =
        group ? group_history(runtime, message, &record) : XLINK_OK;
    if (status != XLINK_OK) {
        return status;
    }
    if (received != NULL &&
        xlink_node_by_id(runtime, message->source) != NULL) {
        return XLINK_DENIED;
    }
    status = group ? group_path(runtime, message, size, ingress)
                   : unicast_path(runtime, message, size, ingress, previous_hop,
                                  &route);
    if (status != XLINK_OK) {
        return status;
    }
    const bool feedback =
        message->type == XLINK_ACK || message->type == XLINK_RESPONSE;
    if (!feedback &&
        ((source != NULL && source->config.max_queued != 0U &&
          source->queued >= source->config.max_queued) ||
         !xlink_port_has_room(runtime, ingress, NULL) ||
         (route != NULL &&
          !xlink_port_has_room(runtime, route->interface_id, NULL)))) {
        return XLINK_BUSY;
    }
    xlink_slot_t* slot;
    status = find_slot(runtime, size, message, &slot);
    if (status != XLINK_OK) {
        return status;
    }
#if XLINK_HAS_SECURITY
    xlink_msg_t sealed;
    if (source != NULL && (message->flags & XLINK_F_SECURE) != 0U) {
        runtime->protected_call = true;
        status = source->config.seal(source->config.security_context, message,
                                     &sealed);
        runtime->protected_call = false;
        if (status != XLINK_OK) {
            return status;
        }
        if (sealed.source != message->source ||
            sealed.destination != message->destination ||
            sealed.session != message->session ||
            sealed.sequence != message->sequence ||
            sealed.type != message->type || sealed.flags != message->flags ||
            sealed.port != message->port || sealed.hops != message->hops ||
            sealed.priority != message->priority) {
            return XLINK_INVALID;
        }
        message = &sealed;
    }
#endif
    slot->length = size;
    if (received == NULL && !group && route == NULL &&
        (message->flags & XLINK_F_SECURE) == 0U) {
        xlink_copy_message(slot, message);
    } else {
        if (received != NULL) {
            memcpy(slot->storage, received, size);
        } else {
            size_t actual = 0U;
            status = xlink_wire_encode(message, slot->storage, slot->capacity,
                                       &actual);
            if (status != XLINK_OK || actual != size) {
                return status == XLINK_OK ? XLINK_INVALID : status;
            }
        }
        /* Rebase the validated view onto the bytes owned by this queue slot. */
        slot->message = *message;
        slot->message.extensions = message->extensions_len == 0U
                                       ? NULL
                                       : slot->storage + XLINK_WIRE_HEADER_SIZE;
        slot->message.payload = message->payload_len == 0U
                                    ? NULL
                                    : slot->storage + XLINK_WIRE_HEADER_SIZE +
                                          message->extensions_len;
    }
    slot->egress = route == NULL ? XLINK_LOCAL_INTERFACE : route->interface_id;
    commit_slot(runtime, slot, ingress, previous_hop, record);
    if (source != NULL) {
        ++source->queued;
        xlink_record_traffic(source->config.stats, true, size);
        xlink_count_event(&runtime->stats.submitted);
    } else {
        xlink_count_event(&runtime->stats.received);
    }
    return XLINK_OK;
}

static xlink_status_t admission_result(xlink_runtime_t* runtime,
                                       xlink_status_t status) {
    if (status == XLINK_BUSY) {
        xlink_count_event(&runtime->stats.backpressure);
    } else if (status != XLINK_OK && status != XLINK_DUPLICATE) {
        xlink_count_event(&runtime->stats.dropped);
    }
    return status;
}

xlink_status_t xlink_runtime_send(xlink_runtime_t* runtime,
                                  const xlink_msg_t* message) {
    if (runtime == NULL || !runtime->live || message == NULL ||
        message->source == 0U) {
        return XLINK_INVALID;
    }
    if (runtime->protected_call) {
        return XLINK_BUSY;
    }
    xlink_runtime_node_t* source = xlink_node_by_id(runtime, message->source);
    if (source == NULL || source->config.session != message->session) {
        return XLINK_DENIED;
    }
    const bool secure = (message->flags & XLINK_F_SECURE) != 0U;
#if !XLINK_HAS_SECURITY
    if (secure) {
        return XLINK_UNSUPPORTED;
    }
#endif
    if ((secure && source->config.seal == NULL) ||
        (!secure && source->config.require_security) ||
        (secure && message->destination > XLINK_UNICAST_MAX)) {
        return XLINK_DENIED;
    }
    xlink_msg_t plain = *message;
    plain.flags &= (uint8_t)~XLINK_F_SECURE;
    size_t size;
    xlink_status_t status = xlink_wire_measure(&plain, &size);
    if (status != XLINK_OK) {
        return admission_result(runtime, status);
    }
    if (secure) {
        const size_t overhead = XLINK_SECURITY_TLV_SIZE + XLINK_AEAD_TAG_SIZE;
        if (size > SIZE_MAX - overhead ||
            plain.payload_len > UINT16_MAX - XLINK_AEAD_TAG_SIZE ||
            plain.extensions_len >
                UINT8_MAX - XLINK_WIRE_HEADER_SIZE - XLINK_SECURITY_TLV_SIZE) {
            return XLINK_NO_SPACE;
        }
        size += overhead;
    }
    if (source->config.max_packet != 0U && size > source->config.max_packet) {
        return XLINK_NO_SPACE;
    }
    return admission_result(runtime, admit(runtime, message, NULL, size,
                                           XLINK_LOCAL_INTERFACE, 0U, source));
}

xlink_status_t xlink_runtime_ingress(xlink_runtime_t* runtime,
                                     uint8_t interface_id,
                                     uint32_t previous_hop,
                                     const uint8_t* packet, size_t size) {
    if (runtime == NULL || !runtime->live || packet == NULL) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
    const xlink_interface_t* iface = xlink_route_interface(
        runtime->interfaces, runtime->interface_count, interface_id);
    if (iface == NULL) {
        return XLINK_NOT_FOUND;
    }
    if (!xlink_route_up(runtime, interface_id)) {
        return XLINK_DENIED;
    }
    if (size > iface->max_packet) {
        return admission_result(runtime, XLINK_NO_SPACE);
    }
    xlink_msg_t message;
    xlink_status_t status = xlink_wire_decode(packet, size, &message);
    if (status == XLINK_OK) {
        status = admit(runtime, &message, packet, size, interface_id,
                       previous_hop, NULL);
    }
    if (status == XLINK_OK) {
        xlink_record_traffic(iface->stats, false, size);
    }
    return admission_result(runtime, status);
}
