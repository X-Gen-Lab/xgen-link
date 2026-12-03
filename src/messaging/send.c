/**
 * \file            send.c
 * \brief           Transaction admission, retained payloads and retry
 * scheduling \author          X-Gen Lab \version         1.0.0 \date 2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include "messaging_internal.h"
#include <string.h>

static xlink_status_t emit_record(xlink_messenger_t* m,
                                  const xlink_pending_t* p,
                                  const uint8_t* payload) {
    uint8_t timestamp[6] = {XLINK_EXT_TIMESTAMP, 4U};
    xlink_msg_t packet = {
        .type = p->type,
        .priority = p->priority,
        .hops = p->hops,
        .flags = p->flags,
        .source = m->config.node,
        .destination = p->destination,
        .port = p->port,
        .sequence = p->sequence,
        .session = m->config.session,
        .payload = payload,
        .payload_len = p->length,
    };
    if (p->timestamp) {
        xlink_put32(timestamp + 2U, p->started);
        packet.extensions = timestamp;
        packet.extensions_len = sizeof(timestamp);
    }
    return m->config.emit(m->config.emit_context, &packet);
}

static xlink_status_t
submit(xlink_messenger_t* m, uint8_t type, uint16_t destination, uint16_t port,
       const void* data, size_t size, const uint32_t* offset,
       const xlink_send_options_t* options, uint32_t now, uint16_t* sequence) {
    const xlink_send_options_t defaults = XLINK_SEND_OPTIONS_INIT;
    const xlink_send_options_t* o = options != NULL ? options : &defaults;
    const size_t prefix = offset != NULL ? 4U : 0U;
    const bool reliable =
        o->reliable || type == XLINK_REQUEST || type == XLINK_STREAM;
    if (m == NULL || m->config.emit == NULL || destination == 0U ||
        o->priority > 7U || (size != 0U && data == NULL) ||
        (destination >= XLINK_GROUP_MIN && (reliable || o->secure)) ||
        (!reliable && o->complete != NULL)) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    if (size > m->config.max_payload || prefix > m->config.max_payload - size) {
        return XLINK_NO_SPACE;
    }
    if (m->next_sequence > UINT16_MAX) {
        return XLINK_EXHAUSTED;
    }

    size_t pending_to_peer = 0U;
    size_t free_index = m->config.pending_count;
    for (size_t i = 0U; reliable && i < m->config.pending_count; ++i) {
        const uint16_t target = m->pending[i].destination;
        if (target == destination) {
            ++pending_to_peer;
        } else if (target == 0U && free_index == m->config.pending_count) {
            free_index = i;
        }
    }
    for (size_t i = 0; i < m->config.peer_count; ++i) {
        const xlink_delivery_peer_t* peer = &m->peers[i];
        if (peer->id == destination && peer->limited) {
            if (prefix + size > peer->max_payload) {
                return XLINK_NO_SPACE;
            }
            if (reliable && pending_to_peer >= peer->max_pending) {
                return XLINK_BUSY;
            }
        }
    }
    xlink_delivery_peer_t* peer_slot = NULL;
    if (reliable) {
        if (m->config.stop_and_wait && pending_to_peer != 0U) {
            return XLINK_BUSY;
        }
        xlink_status_t status =
            xlink_delivery_peer(m, destination, 0U, &peer_slot);
        if (status != XLINK_OK) {
            return status;
        }
    }
    xlink_pending_t record = {
        .started = now,
        .next_try = now + m->config.retry_ms,
        .complete = o->complete,
        .context = o->context,
        .attempts = 1U,
        .destination = destination,
        .port = port,
        .sequence = (uint16_t)m->next_sequence,
        .length = (uint16_t)(size + prefix),
        .type = type,
        .priority = o->priority,
        .hops = o->hops,
        .timestamp = o->timestamp,
        .flags = (uint8_t)((reliable ? XLINK_F_RELIABLE : 0U) |
                           (o->secure ? XLINK_F_SECURE : 0U)),
    };
    const uint8_t* payload = data;
    if (reliable) {
        if (free_index == m->config.pending_count) {
            return XLINK_BUSY;
        }
        uint8_t* slot = m->retained + free_index * m->config.max_payload;
        if (offset != NULL) {
            xlink_put32(slot, *offset);
        }
        if (size != 0U) {
            memcpy(slot + prefix, data, size);
        }
        payload = slot;
    }

    /* Only a successful whole-message enqueue consumes the sequence. */
    m->working = true;
    xlink_status_t status = emit_record(m, &record, payload);
    m->working = false;
    if (status != XLINK_OK) {
        return status;
    }
    if (reliable) {
        peer_slot->id = destination;
        m->pending[free_index] = record;
#if XLINK_PROFILE_LEVEL >= 2
        if (++m->stats.pending > m->stats.high_watermark) {
            m->stats.high_watermark = m->stats.pending;
        }
#endif
    }
    XLINK_DELIVERY_COUNT(m, submitted);
    ++m->next_sequence;
    if (sequence != NULL) {
        *sequence = record.sequence;
    }
    return XLINK_OK;
}

xlink_status_t xlink_messaging_send(xlink_messenger_t* m, uint16_t destination,
                                    uint16_t port, const void* payload,
                                    size_t size,
                                    const xlink_send_options_t* options,
                                    uint32_t now_ms, uint16_t* sequence) {
    return submit(m, XLINK_DATA, destination, port, payload, size, NULL,
                  options, now_ms, sequence);
}

xlink_status_t xlink_request_async(xlink_messenger_t* m, uint16_t destination,
                                   uint16_t port, const void* payload,
                                   size_t size,
                                   const xlink_send_options_t* options,
                                   uint32_t now_ms, uint16_t* sequence) {
    return submit(m, XLINK_REQUEST, destination, port, payload, size, NULL,
                  options, now_ms, sequence);
}

xlink_status_t xlink_publish(xlink_messenger_t* m, uint16_t destination,
                             uint16_t topic, const void* payload, size_t size,
                             const xlink_send_options_t* options,
                             uint32_t now_ms, uint16_t* sequence) {
#if XLINK_HAS_PUBSUB
    return submit(m, XLINK_EVENT, destination, topic, payload, size, NULL,
                  options, now_ms, sequence);
#else
    (void)m;
    (void)destination;
    (void)topic;
    (void)payload;
    (void)size;
    (void)options;
    (void)now_ms;
    (void)sequence;
    return XLINK_UNSUPPORTED;
#endif
}

xlink_status_t xlink_stream_write(xlink_messenger_t* m, uint16_t destination,
                                  uint16_t port, uint32_t offset,
                                  const void* data, size_t size,
                                  const xlink_send_options_t* options,
                                  uint32_t now_ms, uint16_t* sequence) {
#if XLINK_HAS_STREAM
    if (size > UINT32_MAX - offset) {
        return XLINK_INVALID;
    }
    return submit(m, XLINK_STREAM, destination, port, data, size, &offset,
                  options, now_ms, sequence);
#else
    (void)m;
    (void)destination;
    (void)port;
    (void)offset;
    (void)data;
    (void)size;
    (void)options;
    (void)now_ms;
    (void)sequence;
    return XLINK_UNSUPPORTED;
#endif
}

xlink_status_t xlink_stream_read(const xlink_msg_t* m, uint32_t* offset,
                                 const uint8_t** data, size_t* size) {
#if XLINK_HAS_STREAM
    if (m == NULL || offset == NULL || data == NULL || size == NULL ||
        m->type != XLINK_STREAM || m->payload == NULL || m->payload_len < 4U) {
        return XLINK_INVALID;
    }
    uint32_t start = xlink_get32(m->payload);
    size_t count = m->payload_len - 4U;
    if (count > UINT32_MAX - start) {
        return XLINK_INVALID;
    }
    *offset = start;
    *size = count;
    *data = m->payload + 4U;
    return XLINK_OK;
#else
    (void)m;
    (void)offset;
    (void)data;
    (void)size;
    return XLINK_UNSUPPORTED;
#endif
}

static xlink_status_t advance_pending(xlink_messenger_t* m, size_t index,
                                      uint32_t now_ms) {
    xlink_pending_t* p = &m->pending[index];
    if (xlink_due(now_ms, p->started + m->config.timeout_ms) ||
        p->attempts >= m->config.max_attempts) {
        xlink_delivery_complete(m, p, XLINK_TIMEOUT, NULL);
        return XLINK_OK;
    }
    const uint8_t* payload = m->retained + index * m->config.max_payload;
    xlink_status_t status = emit_record(m, p, payload);
    if (xlink_temporary(status)) {
        /* Driver congestion retains the original absolute timeout. */
        p->next_try = now_ms + 1U;
        return XLINK_OK;
    }
    if (status == XLINK_OK) {
        XLINK_DELIVERY_COUNT(m, retransmissions);
        ++p->attempts;
        p->next_try = now_ms + m->config.retry_ms;
    } else {
        xlink_delivery_complete(m, p, status, NULL);
    }
    return status;
}

static bool pending_due(const xlink_messaging_config_t* c,
                        const xlink_pending_t* p, uint32_t now) {
    return p->destination != 0U && (xlink_due(now, p->next_try) ||
                                    xlink_due(now, p->started + c->timeout_ms));
}

xlink_status_t xlink_messaging_poll(xlink_messenger_t* m, uint32_t now_ms,
                                    size_t budget, size_t* used) {
    if (m == NULL || m->config.emit == NULL || used == NULL) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    m->working = true;
    *used = 0U;
    size_t count = (size_t)m->config.pending_count + m->config.history_count;
    xlink_status_t first = XLINK_OK;
    /* Resume at the following slot even with a budget of one. */
    for (size_t scanned = 0U; scanned < count && *used < budget; ++scanned) {
        size_t i = m->cursor;
        m->cursor = i + 1U == count ? 0U : i + 1U;
        xlink_status_t status = XLINK_OK;
        if (i < m->config.pending_count) {
            if (!pending_due(&m->config, &m->pending[i], now_ms)) {
                continue;
            }
            status = advance_pending(m, i, now_ms);
        } else {
            i -= m->config.pending_count;
            xlink_history_t* h = &m->history[i];
            if (h->source == 0U || !h->feedback_pending ||
                !xlink_due(now_ms, h->next_try)) {
                continue;
            }
            if (xlink_due(now_ms, h->expires)) {
                xlink_delivery_retire(m, h);
            } else {
                status = xlink_delivery_feedback(m, i, now_ms);
            }
        }
        ++*used;
        if (first == XLINK_OK && status != XLINK_OK) {
            first = status;
        }
    }
    m->working = false;
    return first;
}

static void include_deadline(uint32_t now, uint32_t deadline, uint32_t* best) {
    uint32_t delay = xlink_due(now, deadline) ? 0U : deadline - now;
    if (delay < *best) {
        *best = delay;
    }
}

bool xlink_messaging_deadline(const xlink_messenger_t* m, uint32_t now_ms,
                              uint32_t* delay_ms) {
    if (m == NULL || m->config.emit == NULL || delay_ms == NULL) {
        return false;
    }
    uint32_t best = UINT32_MAX;
    for (size_t i = 0; i < m->config.pending_count; ++i) {
        const xlink_pending_t* p = &m->pending[i];
        if (p->destination != 0U) {
            include_deadline(now_ms, p->started + m->config.timeout_ms, &best);
            include_deadline(now_ms, p->next_try, &best);
        }
    }
    for (size_t i = 0; i < m->config.history_count; ++i) {
        const xlink_history_t* h = &m->history[i];
        if (h->source != 0U && h->feedback_pending) {
            include_deadline(now_ms, h->next_try, &best);
        }
    }
    if (best == UINT32_MAX) {
        return false;
    }
    *delay_ms = best;
    return true;
}
