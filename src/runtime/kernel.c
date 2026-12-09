/**
 * \file            kernel.c
 * \brief           Static local admission, dispatch and node lifetime
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/runtime/kernel.h>

#include <string.h>

enum { SEEN = 1U, QUEUED = 2U, RUNNING = 4U, RESYNC = 8U, NO_NODE = UINT8_MAX };

/* A complete 255-entry typed table must fit the target address and size ABI.
 * All count/stride products in the admission pass then fit size_t. */
_Static_assert(sizeof(xlink_kernel_node_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_kernel_flow_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_kernel_slot_t) <= SIZE_MAX / UINT8_MAX,
               "kernel table exceeds the target size type");

static uint8_t node_index(const xlink_kernel_config_t* config, uint16_t id) {
    for (unsigned i = 0; i < config->node_count; ++i) {
        if (config->nodes[i].id == id) {
            return (uint8_t)i;
        }
    }
    return NO_NODE;
}

static xlink_kernel_node_t* node_for(const xlink_kernel_t* kernel,
                                     uint16_t id) {
    if (!kernel || !kernel->config) {
        return NULL;
    }
    uint8_t i = node_index(kernel->config, id);
    return i == NO_NODE ? NULL : &kernel->config->nodes[i];
}

static bool is_peer(const xlink_kernel_config_t* c, uint8_t index) {
    return index >= c->node_count - c->peer_count;
}

typedef struct {
    const void* base;
    size_t size;
} region_t;

/* The five top-level objects and the three writable areas of each Flow can
 * all outlive init. Check even partial overlaps before writing any of them. */
static region_t region(const xlink_kernel_t* kernel,
                       const xlink_kernel_config_t* c, unsigned index) {
    switch (index) {
        case 0:
            return (region_t){kernel, sizeof(*kernel)};
        case 1:
            return (region_t){c, sizeof(*c)};
        case 2:
            return (region_t){c->nodes, c->node_count * sizeof(*c->nodes)};
        case 3:
            return (region_t){c->flows, c->flow_count * sizeof(*c->flows)};
        case 4:
            return (region_t){c->slots, c->flow_count * sizeof(*c->slots)};
        default:
            break;
    }
    const xlink_kernel_slot_t* slot = &c->slots[(index - 5U) / 3U];
    switch ((index - 5U) % 3U) {
        case 0:
            return (region_t){slot->data, slot->capacity};
        case 1:
            return (region_t){slot->rpc, slot->rpc ? sizeof(*slot->rpc) : 0};
        default:
            return (region_t){slot->expires_us,
                              slot->expires_us ? sizeof(*slot->expires_us) : 0};
    }
}

static bool disjoint(const xlink_kernel_t* kernel,
                     const xlink_kernel_config_t* c) {
    const unsigned count = 5U + 3U * c->flow_count;
    for (unsigned i = 0; i < count; ++i) {
        region_t current = region(kernel, c, i);
        if (!current.size) {
            continue;
        }
        uintptr_t p = (uintptr_t)current.base;
        if (!p || current.size - 1U > UINTPTR_MAX - p) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            region_t prior = region(kernel, c, j);
            if (prior.size) {
                uintptr_t q = (uintptr_t)prior.base;
                if (p <= q ? q - p < current.size : p - q < prior.size) {
                    return false;
                }
            }
        }
    }
    return true;
}

static xlink_status_t validate_flow(const xlink_kernel_config_t* c,
                                    unsigned i) {
    const xlink_kernel_flow_t* f = &c->flows[i];
    const xlink_kernel_slot_t* s = &c->slots[i];
    if (f->kind != XLINK_KERNEL_SAMPLE && f->kind != XLINK_KERNEL_REQUEST &&
        f->kind != XLINK_KERNEL_RESPONSE) {
        return XLINK_UNSUPPORTED;
    }
    uint8_t source = node_index(c, f->source);
    uint8_t target = node_index(c, f->destination);
    if (!f->schema || !f->source_endpoint || !f->destination_endpoint ||
        f->traffic_class > XLINK_KERNEL_BACKGROUND || source == NO_NODE ||
        target == NO_NODE) {
        return XLINK_INVALID;
    }
    bool outgoing = is_peer(c, target);
    if (outgoing && (is_peer(c, source) || f->receive || s->capacity ||
                     s->data || s->rpc || s->expires_us)) {
        return XLINK_INVALID;
    }
    if (!outgoing) {
        if (f->size > s->capacity) {
            return XLINK_NO_SPACE;
        }
        if (!f->receive || (s->capacity && !s->data) || (f->timed && !c->now) ||
            f->timed != (s->expires_us != NULL) ||
            (f->kind != XLINK_KERNEL_SAMPLE) != (s->rpc != NULL) ||
            ((uintptr_t)s->expires_us % _Alignof(uint64_t)) ||
            ((uintptr_t)s->rpc % _Alignof(xlink_kernel_rpc_t))) {
            return XLINK_INVALID;
        }
    }
    if ((f->kind == XLINK_KERNEL_SAMPLE) != (f->window != 0U) ||
        f->window >= UINT32_C(0x80000000)) {
        return XLINK_INVALID;
    }
    for (unsigned j = 0; j < i; ++j) {
        if (f->id == c->flows[j].id) {
            return XLINK_DUPLICATE;
        }
    }
    return XLINK_OK;
}

xlink_status_t xlink_kernel_init(xlink_kernel_t* kernel,
                                 const xlink_kernel_config_t* c) {
    if (!kernel || !c || (uintptr_t)kernel % _Alignof(xlink_kernel_t) ||
        (uintptr_t)c % _Alignof(xlink_kernel_config_t) || !c->domain ||
        c->peer_count > c->node_count || (c->node_count && !c->nodes) ||
        (c->flow_count && (!c->flows || !c->slots)) ||
        (uintptr_t)c->nodes % _Alignof(xlink_kernel_node_t) ||
        (uintptr_t)c->flows % _Alignof(xlink_kernel_flow_t) ||
        (uintptr_t)c->slots % _Alignof(xlink_kernel_slot_t)) {
        return XLINK_INVALID;
    }
    if (kernel->config) {
        return XLINK_BUSY;
    }
    if (!disjoint(kernel, c)) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < c->node_count; ++i) {
        if (!c->nodes[i].id) {
            return XLINK_INVALID;
        }
        if (node_index(c, c->nodes[i].id) != i) {
            return XLINK_DUPLICATE;
        }
    }
    for (unsigned i = 0; i < c->flow_count; ++i) {
        xlink_status_t result = validate_flow(c, i);
        if (result != XLINK_OK) {
            return result;
        }
    }
    for (unsigned i = 0; i < c->node_count; ++i) {
        c->nodes[i].phase = XLINK_KERNEL_UNBOUND;
        c->nodes[i].generation = 0;
        c->nodes[i].held = 0;
    }
    for (unsigned i = 0; i < c->flow_count; ++i) {
        c->slots[i].source_index = node_index(c, c->flows[i].source);
        c->slots[i].target_index = node_index(c, c->flows[i].destination);
        c->slots[i].flags = 0;
        c->slots[i].sequence = 0;
    }
    kernel->cursor = 0;
    kernel->stepping = false;
    kernel->config = c;
    return XLINK_OK;
}

xlink_status_t xlink_kernel_deinit(xlink_kernel_t* kernel) {
    if (!kernel || !kernel->config) {
        return XLINK_INVALID;
    }
    if (kernel->stepping) {
        return XLINK_BUSY;
    }
    for (unsigned i = 0; i < kernel->config->node_count; ++i) {
        if (kernel->config->nodes[i].phase != XLINK_KERNEL_UNBOUND) {
            return XLINK_BUSY;
        }
    }
    kernel->config = NULL;
    return XLINK_OK;
}

xlink_kernel_state_t xlink_kernel_state(const xlink_kernel_t* kernel,
                                        uint16_t id) {
    const xlink_kernel_node_t* node = node_for(kernel, id);
    return node ? (xlink_kernel_state_t)node->phase : XLINK_KERNEL_ABSENT;
}

xlink_status_t xlink_kernel_bind(xlink_kernel_t* kernel, uint16_t id,
                                 uint64_t generation) {
    xlink_kernel_node_t* node = node_for(kernel, id);
    if (!node) {
        return XLINK_NOT_FOUND;
    }
    if (node->phase != XLINK_KERNEL_UNBOUND) {
        return XLINK_BUSY;
    }
    if (!generation || generation <= node->generation) {
        return XLINK_DENIED;
    }
    const xlink_kernel_config_t* c = kernel->config;
    for (unsigned i = 0; i < c->flow_count; ++i) {
        if (c->flows[i].source == id || c->flows[i].destination == id) {
            c->slots[i].flags = 0;
        }
    }
    node->generation = generation;
    node->phase = XLINK_KERNEL_ACTIVE;
    return XLINK_OK;
}

xlink_status_t xlink_kernel_quiesce(xlink_kernel_t* kernel, uint16_t id,
                                    uint64_t generation) {
    xlink_kernel_node_t* node = node_for(kernel, id);
    if (!node) {
        return XLINK_NOT_FOUND;
    }
    if (!generation || generation != node->generation) {
        return XLINK_DENIED;
    }
    if (node->phase == XLINK_KERNEL_UNBOUND) {
        return XLINK_BUSY;
    }
    if (node->phase == XLINK_KERNEL_ACTIVE) {
        node->phase = XLINK_KERNEL_QUIESCING;
    }
    return XLINK_OK;
}

xlink_status_t xlink_kernel_unbind(xlink_kernel_t* kernel, uint16_t id,
                                   uint64_t generation) {
    xlink_kernel_node_t* node = node_for(kernel, id);
    if (!node) {
        return XLINK_NOT_FOUND;
    }
    if (!generation || generation != node->generation) {
        return XLINK_DENIED;
    }
    if (node->phase != XLINK_KERNEL_DRAINED) {
        return XLINK_BUSY;
    }
    node->phase = XLINK_KERNEL_UNBOUND;
    return XLINK_OK;
}

static xlink_status_t admit_sequence(xlink_kernel_slot_t* s, uint32_t sequence,
                                     uint32_t window) {
    if (s->flags & RESYNC) {
        return XLINK_EXHAUSTED;
    }
    if (s->flags & SEEN) {
        uint32_t distance = sequence - s->sequence;
        if (!distance) {
            return XLINK_DUPLICATE;
        }
        if (distance >= UINT32_C(0x80000000)) {
            return XLINK_DENIED;
        }
        if (distance > window) {
            s->flags |= RESYNC;
            return XLINK_EXHAUSTED;
        }
    }
    return XLINK_OK;
}

static xlink_status_t submit(const xlink_kernel_config_t* c, uint8_t index,
                             const xlink_kernel_message_t* m,
                             const uint64_t* first_us) {
    const xlink_kernel_flow_t* f = &c->flows[index];
    xlink_kernel_slot_t* s = &c->slots[index];
    xlink_kernel_node_t* source = &c->nodes[s->source_index];
    xlink_kernel_node_t* target = &c->nodes[s->target_index];
    if (source->phase != XLINK_KERNEL_ACTIVE ||
        target->phase != XLINK_KERNEL_ACTIVE) {
        return XLINK_BUSY;
    }
    if (m->source_generation != source->generation ||
        m->target_generation != target->generation) {
        return XLINK_DENIED;
    }
    if (m->size != f->size || (m->size && !m->data) ||
        f->timed != (m->expires_us != NULL) ||
        (f->kind == XLINK_KERNEL_SAMPLE) != (m->rpc == NULL)) {
        return XLINK_INVALID;
    }
    if (m->rpc) {
        uint64_t requester = f->kind == XLINK_KERNEL_REQUEST
                                 ? source->generation
                                 : target->generation;
        if (m->rpc->requester_generation != requester) {
            return XLINK_DENIED;
        }
        if (m->rpc->outcome || m->sequence) {
            return XLINK_INVALID;
        }
    }
    if (f->timed) {
        uint64_t now = c->now(c->clock_context);
        if (first_us && now < *first_us) {
            return XLINK_DENIED;
        }
        if (now >= *m->expires_us) {
            return XLINK_TIMEOUT;
        }
    }
    if ((s->flags & RUNNING) || (m->rpc && (s->flags & QUEUED))) {
        return XLINK_BUSY;
    }
    if (!m->rpc) {
        xlink_status_t result = admit_sequence(s, m->sequence, f->window);
        if (result != XLINK_OK) {
            return result;
        }
    }
    /* No resource decision remains after this point. Both endpoint leases
     * cover the queued copy and the entire subsequent callback. */
    if (!(s->flags & QUEUED)) {
        ++source->held;
        if (source != target) {
            ++target->held;
        }
    }
    if (m->size) {
        memmove(s->data, m->data, m->size);
    }
    if (m->rpc) {
        *s->rpc = *m->rpc;
    } else {
        s->sequence = m->sequence;
        s->flags |= SEEN;
    }
    if (f->timed) {
        *s->expires_us = *m->expires_us;
    }
    s->flags |= QUEUED;
    return XLINK_OK;
}

static uint8_t flow_index(const xlink_kernel_config_t* c, uint32_t flow_id) {
    for (unsigned i = 0; i < c->flow_count; ++i) {
        if (c->flows[i].id == flow_id) {
            return (uint8_t)i;
        }
    }
    return UINT8_MAX;
}

xlink_status_t xlink_kernel_describe(const xlink_kernel_t* kernel,
                                     uint32_t flow_id,
                                     xlink_kernel_binding_t* out) {
    if (!kernel || !kernel->config || !out) {
        return XLINK_INVALID;
    }
    const xlink_kernel_config_t* c = kernel->config;
    uint8_t i = flow_index(c, flow_id);
    if (i == UINT8_MAX) {
        return XLINK_NOT_FOUND;
    }
    const xlink_kernel_slot_t* s = &c->slots[i];
    const xlink_kernel_node_t* src = &c->nodes[s->source_index];
    const xlink_kernel_node_t* dst = &c->nodes[s->target_index];
    if (src->phase != XLINK_KERNEL_ACTIVE ||
        dst->phase != XLINK_KERNEL_ACTIVE) {
        return XLINK_BUSY;
    }
    *out = (xlink_kernel_binding_t){.flow = &c->flows[i],
                                    .source_generation = src->generation,
                                    .target_generation = dst->generation,
                                    .domain = c->domain,
                                    .source_peer = is_peer(c, s->source_index),
                                    .target_peer = is_peer(c, s->target_index)};
    return XLINK_OK;
}

static xlink_status_t submit_flow(xlink_kernel_t* kernel, uint32_t flow_id,
                                  const xlink_kernel_message_t* message,
                                  const uint64_t* first_us) {
    if (!kernel || !kernel->config || !message) {
        return XLINK_INVALID;
    }
    const xlink_kernel_config_t* c = kernel->config;
    uint8_t i = flow_index(c, flow_id);
    if (i == UINT8_MAX) {
        return XLINK_NOT_FOUND;
    }
    if (is_peer(c, c->slots[i].target_index) ||
        is_peer(c, c->slots[i].source_index) != (first_us != NULL)) {
        return XLINK_DENIED;
    }
    return submit(c, i, message, first_us);
}

xlink_status_t xlink_kernel_submit(xlink_kernel_t* kernel, uint32_t flow_id,
                                   const xlink_kernel_message_t* message) {
    return submit_flow(kernel, flow_id, message, NULL);
}

xlink_status_t xlink_kernel_ingress(xlink_kernel_t* kernel, uint32_t flow_id,
                                    const xlink_kernel_message_t* message,
                                    uint64_t first_us) {
    return submit_flow(kernel, flow_id, message, &first_us);
}

static void dispatch(const xlink_kernel_config_t* c, uint16_t index) {
    const xlink_kernel_flow_t* f = &c->flows[index];
    xlink_kernel_slot_t* s = &c->slots[index];
    xlink_kernel_node_t* source = &c->nodes[s->source_index];
    xlink_kernel_node_t* target = &c->nodes[s->target_index];
    s->flags &= (uint8_t)~QUEUED;
    if (source->phase == XLINK_KERNEL_ACTIVE &&
        target->phase == XLINK_KERNEL_ACTIVE &&
        (!f->timed || c->now(c->clock_context) < *s->expires_us)) {
        const xlink_kernel_message_t message = {
            .source_generation = source->generation,
            .target_generation = target->generation,
            .sequence = s->rpc ? 0 : s->sequence,
            .rpc = s->rpc,
            .expires_us = s->expires_us,
            .data = s->data,
            .size = f->size};
        s->flags |= RUNNING;
        f->receive(f->context, f, &message);
        s->flags &= (uint8_t)~RUNNING;
    }
    --source->held;
    if (source != target) {
        --target->held;
    }
}

/* Flow slots and lifecycle work share one ring so a replenished Flow cannot
 * starve a sibling that needs to retire. Each manifest has at most 255 of
 * each, hence both position and combined count use at least sixteen bits. */
static bool available(const xlink_kernel_config_t* c, uint16_t index) {
    if (index < c->flow_count) {
        return (c->slots[index].flags & QUEUED) != 0;
    }
    const xlink_kernel_node_t* node = &c->nodes[index - c->flow_count];
    return node->phase == XLINK_KERNEL_QUIESCING && node->held == 0;
}

bool xlink_kernel_ready(const xlink_kernel_t* kernel) {
    if (!kernel || !kernel->config) {
        return false;
    }
    const xlink_kernel_config_t* c = kernel->config;
    uint16_t count = (uint16_t)c->flow_count + c->node_count;
    for (uint16_t i = 0; i < count; ++i) {
        if (available(c, i)) {
            return true;
        }
    }
    return false;
}

bool xlink_kernel_flow_ready(const xlink_kernel_t* kernel, uint8_t index,
                             uint64_t* deadline_us) {
    if (!kernel || !kernel->config || !deadline_us ||
        index >= kernel->config->flow_count ||
        !available(kernel->config, index)) {
        return false;
    }
    const uint64_t* deadline = kernel->config->slots[index].expires_us;
    *deadline_us = deadline ? *deadline : UINT64_MAX;
    return true;
}

xlink_status_t xlink_kernel_step_flow(xlink_kernel_t* kernel, uint8_t index) {
    if (!kernel || !kernel->config || index >= kernel->config->flow_count) {
        return XLINK_INVALID;
    }
    if (kernel->stepping) {
        return XLINK_BUSY;
    }
    if (!available(kernel->config, index)) {
        return XLINK_NOT_FOUND;
    }
    kernel->stepping = true;
    dispatch(kernel->config, index);
    kernel->stepping = false;
    return XLINK_OK;
}

xlink_status_t xlink_kernel_step(xlink_kernel_t* kernel, size_t budget,
                                 size_t* worked) {
    if (!worked) {
        return XLINK_INVALID;
    }
    *worked = 0;
    if (!kernel || !kernel->config) {
        return XLINK_INVALID;
    }
    if (kernel->stepping) {
        return XLINK_BUSY;
    }
    if (!budget) {
        return XLINK_OK;
    }
    kernel->stepping = true;
    const xlink_kernel_config_t* c = kernel->config;
    uint16_t count = (uint16_t)c->flow_count + c->node_count;
    uint16_t skipped = 0;
    while (*worked < budget && skipped < count) {
        uint16_t i = kernel->cursor;
        kernel->cursor = i + 1U == count ? 0 : (uint16_t)(i + 1U);
        if (available(c, i)) {
            if (i < c->flow_count) {
                dispatch(c, i);
            } else {
                c->nodes[i - c->flow_count].phase = XLINK_KERNEL_DRAINED;
            }
            ++*worked;
            skipped = 0;
        } else {
            ++skipped;
        }
    }
    kernel->stepping = false;
    return XLINK_OK;
}
