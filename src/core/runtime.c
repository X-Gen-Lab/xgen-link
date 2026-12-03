/**
 * \file            runtime.c
 * \brief           Static runtime assembly, bounded admission and local
 * switching \author          X-Gen Lab \version         1.0.0 \date 2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "runtime_internal.h"
#include <string.h>

#define MIN_PACKET (XLINK_WIRE_HEADER_SIZE + XLINK_WIRE_CRC_SIZE)

typedef struct {
    uint8_t* base;
    size_t offset;
    bool valid;
} layout_t;

void xlink_count_event(uint32_t* count) {
    if (*count != UINT32_MAX) {
        ++*count;
    }
}

void xlink_record_traffic(xlink_traffic_stats_t* stats, bool tx, size_t size) {
    if (stats != NULL) {
        xlink_count_event(tx ? &stats->tx_packets : &stats->rx_packets);
        uint32_t* bytes = tx ? &stats->tx_bytes : &stats->rx_bytes;
        if (size > UINT32_MAX - *bytes) {
            *bytes = UINT32_MAX;
        } else {
            *bytes += (uint32_t)size;
        }
    }
}

static void* take(layout_t* layout, size_t count, size_t stride,
                  size_t alignment) {
    const size_t padding = (alignment - layout->offset % alignment) % alignment;
    if (!layout->valid || padding > SIZE_MAX - layout->offset) {
        layout->valid = false;
        return NULL;
    }
    const size_t start = layout->offset + padding;
    if (count > (SIZE_MAX - start) / stride) {
        layout->valid = false;
        return NULL;
    }
    layout->offset = start + count * stride;
    return layout->base == NULL ? NULL : layout->base + start;
}

static size_t node_capacity(const xlink_runtime_config_t* config) {
    return config->node_capacity != 0U ? config->node_capacity
                                       : config->node_count;
}

static xlink_status_t validate_node(const xlink_node_config_t* node) {
    if (node->id == 0U || node->id > XLINK_UNICAST_MAX || node->session == 0U ||
        node->receive == NULL ||
        (node->max_packet != 0U && node->max_packet < MIN_PACKET) ||
        (node->group_count != 0U && node->groups == NULL) ||
        node->group_count > SIZE_MAX / sizeof(*node->groups)) {
        return XLINK_INVALID;
    }
#if SIZE_MAX < UINT32_MAX
    if (node->max_packet > SIZE_MAX) {
        return XLINK_NO_SPACE;
    }
#endif
#if !XLINK_HAS_SECURITY
    if (node->require_security || node->open != NULL || node->seal != NULL) {
        return XLINK_UNSUPPORTED;
    }
#endif
    if (node->require_security && (node->open == NULL || node->seal == NULL)) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < node->group_count; ++i) {
        if (node->groups[i] < XLINK_GROUP_MIN ||
            node->groups[i] == XLINK_BROADCAST) {
            return XLINK_INVALID;
        }
    }
    return XLINK_OK;
}

static xlink_status_t validate(const xlink_runtime_config_t* config) {
    if (config == NULL || config->queues == NULL ||
        config->queue_class_count == 0U ||
        config->queue_class_count > SIZE_MAX / sizeof(*config->queues) ||
        config->node_count > SIZE_MAX / sizeof(*config->nodes) ||
        config->interface_count > SIZE_MAX / sizeof(*config->interfaces) ||
        config->route_count > SIZE_MAX / sizeof(*config->routes) ||
        config->node_count > node_capacity(config) ||
        node_capacity(config) > XLINK_UNICAST_MAX ||
        (config->nodes == NULL && config->node_count != 0U) ||
        (config->interfaces == NULL && config->interface_count != 0U) ||
        config->interface_count > XLINK_LOCAL_INTERFACE ||
        (config->routes == NULL && config->route_count != 0U) ||
        config->group_lifetime_ms >= UINT32_C(0x80000000) ||
        config->queue_lifetime_ms >= UINT32_C(0x80000000) ||
        ((config->group_history == 0U) != (config->group_lifetime_ms == 0U))) {
        return XLINK_INVALID;
    }
#if !XLINK_HAS_ROUTING
    if (config->forward || config->learned_capacity != 0U) {
        return XLINK_UNSUPPORTED;
    }
#endif
    size_t slots = 0U;
    for (size_t i = 0; i < config->queue_class_count; ++i) {
        const xlink_queue_class_t* queue = &config->queues[i];
        if (queue->count == 0U || queue->packet_size < MIN_PACKET ||
            (size_t)queue->count > UINT16_MAX - slots) {
            return XLINK_INVALID;
        }
#if SIZE_MAX < UINT32_MAX
        if (queue->packet_size > SIZE_MAX) {
            return XLINK_NO_SPACE;
        }
#endif
        slots += queue->count;
    }
    if (config->reserved_urgent > slots ||
        config->reserved_feedback > slots - config->reserved_urgent) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < config->interface_count; ++i) {
        const xlink_interface_t* iface = &config->interfaces[i];
#if SIZE_MAX < UINT32_MAX
        if (iface->max_packet > SIZE_MAX) {
            return XLINK_NO_SPACE;
        }
#endif
        if (iface->id == XLINK_LOCAL_INTERFACE || iface->transmit == NULL ||
            iface->max_packet < MIN_PACKET ||
            xlink_route_interface(config->interfaces, i, iface->id) != NULL) {
            return XLINK_INVALID;
        }
    }
    for (size_t i = 0; i < config->route_count; ++i) {
        const xlink_route_t* route = &config->routes[i];
        if (!xlink_route_valid(route, config->interfaces,
                               config->interface_count)) {
            return XLINK_INVALID;
        }
        if (route->first >= XLINK_GROUP_MIN) {
            if (config->forward && config->group_history == 0U) {
                return XLINK_INVALID;
            }
            for (size_t j = 0; j < i; ++j) {
                const xlink_route_t* other = &config->routes[j];
                if (other->first == route->first &&
                    other->interface_id == route->interface_id &&
                    other->next_hop == route->next_hop) {
                    return XLINK_INVALID;
                }
            }
        }
    }
    for (size_t i = 0; i < config->node_count; ++i) {
        const xlink_status_t status = validate_node(&config->nodes[i]);
        if (status != XLINK_OK) {
            return status;
        }
        for (size_t j = 0; j < i; ++j) {
            if (config->nodes[i].id == config->nodes[j].id) {
                return XLINK_INVALID;
            }
        }
    }
    return XLINK_OK;
}

/** \brief           Size and initialize the very same regions in both passes.
 */
static bool layout_runtime(const xlink_runtime_config_t* config, uint8_t* base,
                           size_t* bytes) {
    layout_t layout = {.base = base, .valid = true};
    xlink_runtime_t* runtime =
        take(&layout, 1, sizeof(*runtime), _Alignof(xlink_runtime_t));
    size_t slot_count = 0U;
    for (size_t i = 0; i < config->queue_class_count; ++i) {
        slot_count += config->queues[i].count;
    }
    xlink_runtime_node_t* nodes =
        take(&layout, node_capacity(config), sizeof(*nodes),
             _Alignof(xlink_runtime_node_t));
    xlink_slot_t* slots =
        take(&layout, slot_count, sizeof(*slots), _Alignof(xlink_slot_t));
    xlink_learned_route_t* learned =
        take(&layout, config->learned_capacity, sizeof(*learned),
             _Alignof(xlink_learned_route_t));
    xlink_group_record_t* groups =
        take(&layout, config->group_history, sizeof(*groups),
             _Alignof(xlink_group_record_t));
    bool* interface_up = take(&layout, config->interface_count,
                              sizeof(*interface_up), _Alignof(bool));
    size_t index = 0U;
    for (size_t i = 0; i < config->queue_class_count; ++i) {
        const xlink_queue_class_t* queue = &config->queues[i];
        const size_t size = (size_t)queue->packet_size;
        uint8_t* storage = take(&layout, queue->count, size, 1U);
        if (base != NULL) {
            for (size_t j = 0; j < queue->count; ++j) {
                slots[index].storage = storage + j * size;
                slots[index].feedback_only = queue->feedback_only;
                slots[index++].capacity = size;
            }
        }
    }
    if (!layout.valid) {
        return false;
    }
    if (runtime != NULL) {
        runtime->slots = slots;
        runtime->slot_count = (uint16_t)slot_count;
        runtime->head = XLINK_SLOT_END;
        runtime->tail = XLINK_SLOT_END;
        runtime->nodes = nodes;
        runtime->node_capacity = node_capacity(config);
        runtime->interfaces = config->interfaces;
        runtime->interface_count = config->interface_count;
        runtime->interface_up = interface_up;
        for (size_t i = 0; i < config->interface_count; ++i) {
            interface_up[i] = true;
        }
        runtime->routes = config->routes;
        runtime->route_count = config->route_count;
        runtime->learned = learned;
        runtime->learned_capacity = config->learned_capacity;
        runtime->groups = groups;
        runtime->group_capacity = config->group_history;
        runtime->group_lifetime = config->group_lifetime_ms;
        runtime->reserved_urgent = config->reserved_urgent;
        runtime->reserved_feedback = config->reserved_feedback;
        runtime->queue_lifetime = config->queue_lifetime_ms;
        runtime->priority_burst =
            config->priority_burst == 0U ? 8U : config->priority_burst;
        runtime->forward = config->forward;
        runtime->live = true;
        for (size_t i = 0; i < config->node_count; ++i) {
            nodes[i].config = config->nodes[i];
            nodes[i].born = ++runtime->generation;
        }
    }
    *bytes = layout.offset;
    return true;
}

xlink_status_t xlink_runtime_requirements(const xlink_runtime_config_t* config,
                                          size_t* bytes, size_t* alignment) {
    if (bytes == NULL || alignment == NULL || bytes == alignment) {
        return XLINK_INVALID;
    }
    xlink_status_t status = validate(config);
    if (status != XLINK_OK) {
        return status;
    }
    if (!layout_runtime(config, NULL, bytes)) {
        return XLINK_NO_SPACE;
    }

    /* Contains a representative of every alignment used in workspace regions.
     */
    union layout_alignment {
        xlink_runtime_t runtime;
        xlink_runtime_node_t node;
        xlink_slot_t slot;
        xlink_learned_route_t route;
        xlink_group_record_t group;
    };

    *alignment = _Alignof(union layout_alignment);
    return XLINK_OK;
}

/* A subtraction checks spans without overflowing on 16-bit address spaces. */
static bool overlap(const void* a, size_t a_size, const void* b,
                    size_t b_size) {
    if (a_size == 0U || b_size == 0U || a == NULL || b == NULL) {
        return false;
    }
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= y ? y - x < a_size : x - y < b_size;
}

static bool overlap_config(const xlink_runtime_config_t* c, const void* p,
                           size_t size, bool check_context) {
    if (overlap(c, sizeof(*c), p, size) ||
        overlap(c->nodes, c->node_count * sizeof(*c->nodes), p, size) ||
        overlap(c->interfaces, c->interface_count * sizeof(*c->interfaces), p,
                size) ||
        overlap(c->routes, c->route_count * sizeof(*c->routes), p, size) ||
        overlap(c->queues, c->queue_class_count * sizeof(*c->queues), p,
                size)) {
        return true;
    }
    for (size_t i = 0; i < c->node_count; ++i) {
        const xlink_node_config_t* n = &c->nodes[i];
        if (overlap(n->groups, n->group_count * sizeof(*n->groups), p, size) ||
            overlap(n->stats, sizeof(*n->stats), p, size) ||
            (check_context && (overlap(n->context, 1U, p, size) ||
                               overlap(n->security_context, 1U, p, size)))) {
            return true;
        }
    }
    for (size_t i = 0; i < c->interface_count; ++i) {
        if (overlap(c->interfaces[i].stats, sizeof(*c->interfaces[i].stats), p,
                    size) ||
            (check_context && overlap(c->interfaces[i].context, 1U, p, size))) {
            return true;
        }
    }
    return false;
}

xlink_status_t xlink_runtime_init(const xlink_runtime_config_t* config,
                                  void* workspace, size_t bytes,
                                  xlink_runtime_t** out) {
    if (workspace == NULL || out == NULL) {
        return XLINK_INVALID;
    }
    size_t needed, alignment;
    xlink_status_t status =
        xlink_runtime_requirements(config, &needed, &alignment);
    if (status != XLINK_OK) {
        return status;
    }
    if ((uintptr_t)workspace % alignment != 0U) {
        return XLINK_INVALID;
    }
    if (bytes < needed) {
        return XLINK_NO_SPACE;
    }
    if (overlap(workspace, needed, out, sizeof(*out)) ||
        overlap_config(config, workspace, needed, true) ||
        overlap_config(config, out, sizeof(*out), false)) {
        return XLINK_INVALID;
    }
    memset(workspace, 0, needed);
    (void)layout_runtime(config, workspace, &needed);
    *out = workspace;
    return XLINK_OK;
}

xlink_runtime_node_t* xlink_node_by_id(xlink_runtime_t* runtime, uint16_t id) {
    for (size_t i = 0; i < runtime->node_capacity; ++i) {
        if (runtime->nodes[i].config.id == id) {
            return &runtime->nodes[i];
        }
    }
    return NULL;
}

xlink_status_t xlink_runtime_add_node(xlink_runtime_t* runtime,
                                      const xlink_node_config_t* config) {
    if (runtime == NULL || !runtime->live || config == NULL) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
    xlink_status_t status = validate_node(config);
    if (status != XLINK_OK) {
        return status;
    }
    if (xlink_node_by_id(runtime, config->id) != NULL) {
        return XLINK_INVALID;
    }
    /* An address changes ownership only when old packets can no longer present
     * it as a remote source or use it as a transit destination. */
    for (uint16_t i = runtime->head; i != XLINK_SLOT_END;
         i = runtime->slots[i].next) {
        const xlink_msg_t* m = &runtime->slots[i].message;
        if (m->source == config->id || m->destination == config->id) {
            return XLINK_BUSY;
        }
    }
    xlink_runtime_node_t* free_node = xlink_node_by_id(runtime, 0U);
    if (free_node == NULL) {
        return XLINK_NO_SPACE;
    }
    if (runtime->generation == UINT32_MAX) {
        return XLINK_EXHAUSTED;
    }
    /* Snapshot generations stop late joiners receiving past group traffic. */
    *free_node = (xlink_runtime_node_t){.config = *config,
                                        .born = ++runtime->generation};
    return XLINK_OK;
}

void xlink_release_slot(xlink_runtime_t* runtime, uint16_t index,
                        uint16_t previous) {
    xlink_slot_t* slot = &runtime->slots[index];
    if (previous == XLINK_SLOT_END) {
        runtime->head = slot->next;
    } else {
        runtime->slots[previous].next = slot->next;
    }
    if (index == runtime->tail) {
        runtime->tail = previous;
    }
    if (slot->ingress == XLINK_LOCAL_INTERFACE) {
        xlink_runtime_node_t* source =
            xlink_node_by_id(runtime, slot->message.source);
        if (source != NULL) {
            --source->queued;
        }
    }
#if XLINK_HAS_SECURITY
    if (slot->opened) {
        volatile uint8_t* bytes = slot->storage;
        for (size_t i = 0; i < slot->length; ++i) {
            bytes[i] = 0U;
        }
    }
#endif
    slot->used = false;
    --runtime->stats.queued;
}

xlink_status_t xlink_runtime_remove_node(xlink_runtime_t* runtime,
                                         uint16_t id) {
    if (runtime == NULL || !runtime->live || id == 0U ||
        id > XLINK_UNICAST_MAX) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
    xlink_runtime_node_t* node = xlink_node_by_id(runtime, id);
    if (node == NULL) {
        return XLINK_NOT_FOUND;
    }
    uint16_t previous = XLINK_SLOT_END;
    uint16_t index = runtime->head;
    while (index != XLINK_SLOT_END) {
        const xlink_slot_t* slot = &runtime->slots[index];
        uint16_t next = slot->next;
        if (slot->message.destination == id ||
            (slot->ingress == XLINK_LOCAL_INTERFACE &&
             slot->message.source == id)) {
            xlink_release_slot(runtime, index, previous);
        } else {
            previous = index;
        }
        index = next;
    }
    *node = (xlink_runtime_node_t){0};
    return XLINK_OK;
}

xlink_status_t xlink_runtime_destroy(xlink_runtime_t* runtime) {
    if (runtime == NULL || !runtime->live) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
    while (runtime->head != XLINK_SLOT_END) {
        xlink_release_slot(runtime, runtime->head, XLINK_SLOT_END);
    }
    runtime->live = false;
    return XLINK_OK;
}
