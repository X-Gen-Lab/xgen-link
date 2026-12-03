/**
 * \file            messaging.c
 * \brief           Delivery storage layout and node incarnation ownership
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include "messaging_internal.h"
#include <string.h>
#include <xlink/runtime.h>

typedef struct {
    size_t pending;
    size_t history;
    size_t peers;
    size_t samples;
    size_t retained;
    size_t replies;
    size_t bytes;
} delivery_layout_t;

static bool interval_valid(uint32_t value) {
    return value != 0U && value < UINT32_C(0x80000000);
}

/* All offsets are calculated before memory is touched. This also covers
 * targets whose size_t is narrower than the total configured pool capacity. */
static bool area(size_t* total, size_t alignment, size_t count, size_t stride,
                 size_t* offset) {
    size_t padding = (alignment - *total % alignment) % alignment;
    if (padding > SIZE_MAX - *total) {
        return false;
    }
    *offset = *total + padding;
    if (count != 0U && stride > (SIZE_MAX - *offset) / count) {
        return false;
    }
    *total = *offset + count * stride;
    return true;
}

static xlink_status_t measure(const xlink_messaging_config_t* c,
                              delivery_layout_t* l) {
    if (c == NULL || c->node == 0U || c->node > XLINK_UNICAST_MAX ||
        c->session == 0U || c->emit == NULL ||
        (c->service_count != 0U && c->services == NULL) ||
        (c->subscription_count != 0U && c->subscriptions == NULL)) {
        return XLINK_INVALID;
    }
    if ((c->pending_count != 0U &&
         (c->max_attempts == 0U || !interval_valid(c->timeout_ms) ||
          !interval_valid(c->retry_ms) || c->peer_count == 0U)) ||
        (c->history_count != 0U &&
         (!interval_valid(c->history_ms) || c->peer_count == 0U))) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < c->service_count; ++i) {
        if (c->services[i].handle == NULL) {
            return XLINK_INVALID;
        }
        for (size_t j = 0; j < i; ++j) {
            if (c->services[i].port == c->services[j].port) {
                return XLINK_INVALID;
            }
        }
    }
    bool samples = false;
    for (size_t i = 0; i < c->subscription_count; ++i) {
        const xlink_subscription_t* s = &c->subscriptions[i];
        if ((s->type != XLINK_DATA && s->type != XLINK_EVENT) ||
            s->receive == NULL || s->source > XLINK_UNICAST_MAX ||
            s->max_age_ms >= UINT32_C(0x80000000) ||
            (s->latest_only && (s->source == 0U || c->peer_count == 0U))) {
            return XLINK_INVALID;
        }
#if !XLINK_HAS_PUBSUB
        if (s->type == XLINK_EVENT) {
            return XLINK_UNSUPPORTED;
        }
#endif
        for (size_t j = 0; j < i; ++j) {
            const xlink_subscription_t* t = &c->subscriptions[j];
            if (s->port == t->port && s->source == t->source &&
                s->type == t->type) {
                return XLINK_INVALID;
            }
        }
        samples |= s->latest_only;
    }
    l->bytes = sizeof(xlink_messenger_t);
    if (!area(&l->bytes, _Alignof(xlink_pending_t), c->pending_count,
              sizeof(xlink_pending_t), &l->pending) ||
        !area(&l->bytes, _Alignof(xlink_history_t), c->history_count,
              sizeof(xlink_history_t), &l->history) ||
        !area(&l->bytes, _Alignof(xlink_delivery_peer_t), c->peer_count,
              sizeof(xlink_delivery_peer_t), &l->peers) ||
        !area(&l->bytes, _Alignof(xlink_sample_t),
              samples ? c->subscription_count : 0U, sizeof(xlink_sample_t),
              &l->samples) ||
        !area(&l->bytes, 1U, c->pending_count, c->max_payload, &l->retained) ||
        !area(&l->bytes, 1U, c->history_count, c->max_reply, &l->replies)) {
        return XLINK_NO_SPACE;
    }
    return XLINK_OK;
}

xlink_status_t
xlink_messaging_requirements(const xlink_messaging_config_t* config,
                             size_t* bytes, size_t* alignment) {
    if (bytes == NULL || alignment == NULL) {
        return XLINK_INVALID;
    }
    delivery_layout_t layout;
    xlink_status_t status = measure(config, &layout);
    if (status == XLINK_OK) {
        *bytes = layout.bytes;
        *alignment = _Alignof(xlink_messenger_t);
    }
    return status;
}

xlink_status_t xlink_messaging_init(const xlink_messaging_config_t* config,
                                    void* workspace, size_t bytes,
                                    xlink_messenger_t** out) {
    if (workspace == NULL || out == NULL ||
        (uintptr_t)workspace % _Alignof(xlink_messenger_t) != 0U) {
        return XLINK_INVALID;
    }
    delivery_layout_t layout;
    xlink_status_t status = measure(config, &layout);
    if (status != XLINK_OK) {
        return status;
    }
    if (bytes < layout.bytes) {
        return XLINK_NO_SPACE;
    }
    uint8_t* base = workspace;
    xlink_messenger_t* m = workspace;
    memset(base, 0, layout.bytes);
    m->config = *config;
    m->pending = (void*)(base + layout.pending);
    m->history = (void*)(base + layout.history);
    m->peers = (void*)(base + layout.peers);
    m->samples = (void*)(base + layout.samples);
    m->retained = base + layout.retained;
    m->replies = base + layout.replies;
    *out = m;
    return XLINK_OK;
}

xlink_status_t xlink_messaging_emit_runtime(void* context,
                                            const xlink_msg_t* message) {
    return xlink_runtime_send(context, message);
}

void xlink_delivery_complete(xlink_messenger_t* m, xlink_pending_t* pending,
                             xlink_status_t result,
                             const xlink_msg_t* response) {
    xlink_completion_fn complete = pending->complete;
    void* context = pending->context;
#if XLINK_PROFILE_LEVEL >= 2
    --m->stats.pending;
    if (response == NULL && result == XLINK_TIMEOUT) {
        XLINK_DELIVERY_COUNT(m, timeouts);
    }
#endif
    uint16_t peer = pending->destination;
    pending->destination = 0U;
    for (size_t i = 0U; i < m->config.peer_count; ++i) {
        xlink_delivery_peer_t* slot = &m->peers[i];
        if (slot->id == peer && slot->session == 0U) {
            bool in_use = false;
            for (size_t j = 0U; j < m->config.pending_count; ++j) {
                in_use |= m->pending[j].destination == peer;
            }
            if (!in_use) {
                *slot = (xlink_delivery_peer_t){0};
            }
            break;
        }
    }
    if (complete != NULL) {
        complete(context, result, response);
    }
}

xlink_status_t xlink_messaging_destroy(xlink_messenger_t* m) {
    if (m == NULL || m->config.emit == NULL) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    m->working = true;
    m->config.emit = NULL;
    for (size_t i = 0; i < m->config.pending_count; ++i) {
        if (m->pending[i].destination != 0U) {
            xlink_delivery_complete(m, &m->pending[i], XLINK_CANCELLED, NULL);
        }
    }
    memset(m, 0, sizeof(*m));
    return XLINK_OK;
}

xlink_status_t xlink_messaging_cancel(xlink_messenger_t* m, uint16_t sequence) {
    if (m == NULL || m->config.emit == NULL) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    for (size_t i = 0; i < m->config.pending_count; ++i) {
        xlink_pending_t* p = &m->pending[i];
        if (p->destination != 0U && p->sequence == sequence) {
            m->working = true;
            xlink_delivery_complete(m, p, XLINK_CANCELLED, NULL);
            m->working = false;
            return XLINK_OK;
        }
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_delivery_peer(xlink_messenger_t* m, uint16_t peer,
                                   uint32_t session,
                                   xlink_delivery_peer_t** slot) {
    xlink_delivery_peer_t* empty = NULL;
    for (size_t i = 0; i < m->config.peer_count; ++i) {
        xlink_delivery_peer_t* p = &m->peers[i];
        if (p->id == peer) {
            if (p->session != 0U && session != 0U && p->session != session) {
                return XLINK_DENIED;
            }
            *slot = p;
            return XLINK_OK;
        }
        if (empty == NULL && p->id == 0U) {
            empty = p;
        }
    }
    if (empty == NULL) {
        return XLINK_NO_SPACE;
    }
    *slot = empty;
    return XLINK_OK;
}

static xlink_status_t retire_peer(xlink_messenger_t* m, uint16_t peer) {
    for (size_t i = 0; i < m->config.pending_count; ++i) {
        if (m->pending[i].destination == peer) {
            return XLINK_BUSY;
        }
    }
    for (size_t i = 0; i < m->config.history_count; ++i) {
        if (m->history[i].source == peer) {
            m->history[i].source = 0U;
        }
    }
    for (size_t i = 0; i < m->config.subscription_count; ++i) {
        const xlink_subscription_t* s = &m->config.subscriptions[i];
        if (s->latest_only && s->source == peer) {
            m->samples[i].used = false;
        }
    }
    return XLINK_OK;
}

xlink_status_t xlink_messaging_bind_peer(xlink_messenger_t* m, uint16_t peer,
                                         uint32_t session) {
    if (m == NULL || m->config.emit == NULL || peer == 0U ||
        peer > XLINK_UNICAST_MAX || session == 0U) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    xlink_delivery_peer_t* slot = NULL;
    for (size_t i = 0; i < m->config.peer_count; ++i) {
        if (m->peers[i].id == peer) {
            if (m->peers[i].session == session) {
                return XLINK_OK;
            }
            if (m->peers[i].session != 0U) {
                xlink_status_t status = retire_peer(m, peer);
                if (status != XLINK_OK) {
                    return status;
                }
            }
            m->peers[i].has_retired = false;
            slot = &m->peers[i];
            break;
        }
        if (slot == NULL && m->peers[i].id == 0U) {
            slot = &m->peers[i];
        }
    }
    if (slot == NULL) {
        return XLINK_NO_SPACE;
    }
    slot->id = peer;
    slot->session = session;
    return XLINK_OK;
}

xlink_status_t xlink_messaging_close_peer(xlink_messenger_t* m, uint16_t peer) {
    if (m == NULL || m->config.emit == NULL || peer == 0U ||
        peer > XLINK_UNICAST_MAX) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    for (size_t i = 0; i < m->config.peer_count; ++i) {
        if (m->peers[i].id == peer) {
            xlink_status_t status = retire_peer(m, peer);
            if (status == XLINK_OK) {
                m->peers[i] = (xlink_delivery_peer_t){0};
            }
            return status;
        }
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_messaging_limit_peer(xlink_messenger_t* m, uint16_t peer,
                                          uint16_t max_payload,
                                          uint16_t max_pending) {
    if (m == NULL || m->config.emit == NULL || peer == 0U ||
        peer > XLINK_UNICAST_MAX) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    for (size_t i = 0; i < m->config.peer_count; ++i) {
        xlink_delivery_peer_t* p = &m->peers[i];
        if (p->id != peer) {
            continue;
        }
        size_t in_flight = 0U;
        for (size_t j = 0; j < m->config.pending_count; ++j) {
            const xlink_pending_t* tx = &m->pending[j];
            if (tx->destination == peer &&
                (++in_flight > max_pending || tx->length > max_payload)) {
                return XLINK_BUSY;
            }
        }
        p->max_pending = max_pending;
        p->max_payload = max_payload;
        p->limited = true;
        return XLINK_OK;
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_messaging_remaining_sequences(const xlink_messenger_t* m,
                                                   uint32_t* remaining) {
    if (m == NULL || m->config.emit == NULL || remaining == NULL) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    *remaining = (uint32_t)UINT16_MAX + 1U - m->next_sequence;
    return XLINK_OK;
}

xlink_status_t xlink_messaging_stats(const xlink_messenger_t* m,
                                     xlink_messaging_stats_t* out) {
    if (m == NULL || m->config.emit == NULL || out == NULL) {
        return XLINK_INVALID;
    }
#if XLINK_PROFILE_LEVEL >= 2
    *out = m->stats;
    return XLINK_OK;
#else
    return XLINK_UNSUPPORTED;
#endif
}
