/**
 * \file            receive.c
 * \brief           Local acceptance, duplicate responses and freshness checks
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include "messaging_internal.h"

typedef struct {
    xlink_status_t result;
    uint32_t timestamp;
    bool has_timestamp;
} message_metadata_t;

static xlink_status_t metadata(const xlink_msg_t* msg,
                               message_metadata_t* out) {
    bool has_result = false;
    for (size_t i = 0U; i < msg->extensions_len;) {
        if (msg->extensions_len - i < 2U) {
            return XLINK_CORRUPT;
        }
        const uint8_t* ext = msg->extensions + i;
        const uint8_t type = ext[0];
        const size_t size = ext[1];
        i += 2U;
        if (size > msg->extensions_len - i) {
            return XLINK_CORRUPT;
        }
        i += size;
        if (type == XLINK_EXT_RESULT) {
            if (has_result || msg->type != XLINK_RESPONSE || size != 1U ||
                ext[2] > XLINK_CANCELLED) {
                return XLINK_CORRUPT;
            }
            has_result = true;
            out->result = (xlink_status_t)ext[2];
        } else if (type == XLINK_EXT_TIMESTAMP) {
            if (out->has_timestamp || size != 4U) {
                return XLINK_CORRUPT;
            }
            out->has_timestamp = true;
            out->timestamp = xlink_get32(ext + 2U);
        } else if (type == XLINK_EXT_REFERENCE) {
            if (msg->type != XLINK_ACK && msg->type != XLINK_RESPONSE) {
                return XLINK_CORRUPT;
            }
        } else if (type == 0U || (type & 0x80U) != 0U) {
            return XLINK_UNSUPPORTED;
        }
    }
    if (out->result != XLINK_OK && msg->payload_len != 0U) {
        return XLINK_CORRUPT;
    }
    return XLINK_OK;
}

static xlink_status_t accept_feedback(xlink_messenger_t* m,
                                      const xlink_msg_t* msg, uint32_t now,
                                      xlink_status_t result) {
    uint32_t session;
    uint16_t sequence;
    xlink_status_t status = xlink_wire_get_reference(msg, &session, &sequence);
    if (status != XLINK_OK) {
        return status;
    }
    if (session != m->config.session) {
        return XLINK_NOT_FOUND;
    }
    for (size_t i = 0U; i < m->config.pending_count; ++i) {
        xlink_pending_t* p = &m->pending[i];
        if (p->destination != msg->source || p->sequence != sequence ||
            p->port != msg->port ||
            (p->type == XLINK_REQUEST) != (msg->type == XLINK_RESPONSE)) {
            continue;
        }
        if ((p->flags & XLINK_F_SECURE) != 0U &&
            (msg->flags & XLINK_F_SECURE) == 0U) {
            return XLINK_DENIED;
        }
        xlink_delivery_peer_t* peer;
        status = xlink_delivery_peer(m, msg->source, msg->session, &peer);
        if (status != XLINK_OK) {
            return status;
        }
        if (xlink_due(now, p->started + m->config.timeout_ms) ||
            (p->attempts == m->config.max_attempts &&
             xlink_due(now, p->next_try))) {
            xlink_delivery_complete(m, p, XLINK_TIMEOUT, NULL);
            return XLINK_TIMEOUT;
        }
        peer->session = msg->session;
        peer->id = msg->source;
        xlink_delivery_complete(m, p, result,
                                msg->type == XLINK_RESPONSE ? msg : NULL);
        return XLINK_OK;
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_delivery_feedback(xlink_messenger_t* m, size_t index,
                                       uint32_t now) {
    xlink_history_t* h = &m->history[index];
    const bool rpc = h->type == XLINK_REQUEST;
    uint8_t extensions[XLINK_REFERENCE_SIZE + 3U];
    xlink_wire_reference(extensions, h->session, h->sequence);
    xlink_msg_t reply = {
        .type = rpc ? XLINK_RESPONSE : XLINK_ACK,
        .priority = h->priority,
        .hops = 16U,
        .source = m->config.node,
        .destination = h->source,
        .port = h->port,
        .sequence = h->reply_sequence,
        .session = m->config.session,
        .flags = h->flags & XLINK_F_SECURE,
        .extensions = extensions,
        .extensions_len = XLINK_REFERENCE_SIZE,
        .payload = m->replies + index * m->config.max_reply,
        .payload_len = h->reply_length,
    };
    if (rpc && h->result != XLINK_OK) {
        extensions[XLINK_REFERENCE_SIZE] = XLINK_EXT_RESULT;
        extensions[XLINK_REFERENCE_SIZE + 1U] = 1U;
        extensions[XLINK_REFERENCE_SIZE + 2U] = h->result;
        reply.extensions_len += 3U;
    }
    xlink_status_t status = m->config.emit(m->config.emit_context, &reply);
    h->feedback_pending = xlink_temporary(status);
    if (h->feedback_pending) {
        h->next_try = now + 1U;
        return XLINK_OK;
    }
    return status;
}

static xlink_status_t call_service(const xlink_messenger_t* m,
                                   const xlink_msg_t* msg, uint8_t* bytes,
                                   size_t capacity, size_t* length) {
    xlink_rpc_handler_fn handle = m->config.default_service;
    void* context = m->config.default_service_context;
    for (size_t i = 0; i < m->config.service_count; ++i) {
        const xlink_service_entry_t* service = &m->config.services[i];
        if (service->port == msg->port) {
            handle = service->handle;
            context = service->context;
            break;
        }
    }
    if (handle == NULL) {
        return XLINK_NOT_FOUND;
    }
    return handle(context, msg, bytes, capacity, length);
}

static size_t subscription(const xlink_messaging_config_t* c,
                           const xlink_msg_t* msg) {
    size_t wildcard = c->subscription_count;
    for (size_t i = 0; i < c->subscription_count; ++i) {
        const xlink_subscription_t* s = &c->subscriptions[i];
        if (s->type == msg->type && s->port == msg->port) {
            if (s->source == msg->source) {
                return i;
            }
            if (s->source == 0U) {
                wildcard = i;
            }
        }
    }
    return wildcard;
}

static xlink_status_t deliver(xlink_messenger_t* m, const xlink_msg_t* msg,
                              const message_metadata_t* meta, uint32_t now,
                              size_t index) {
    if (index == m->config.subscription_count) {
        return m->config.on_message == NULL
                   ? XLINK_NOT_FOUND
                   : m->config.on_message(m->config.message_context, msg, now);
    }
    const xlink_subscription_t* s = &m->config.subscriptions[index];
    if (s->max_age_ms != 0U &&
        (!meta->has_timestamp || now - meta->timestamp > s->max_age_ms)) {
        return XLINK_TIMEOUT;
    }
    if (s->latest_only && m->samples[index].used &&
        msg->sequence <= m->samples[index].sequence) {
        return XLINK_DUPLICATE;
    }
    xlink_status_t status = s->receive(s->context, msg, now);
    if (status == XLINK_OK && s->latest_only) {
        m->samples[index].sequence = msg->sequence;
        m->samples[index].used = true;
    }
    return status;
}

void xlink_delivery_retire(xlink_messenger_t* m, xlink_history_t* h) {
    xlink_delivery_peer_t* peer = &m->peers[h->peer_index];
    if (!peer->has_retired || h->sequence > peer->retired_sequence) {
        peer->retired_sequence = h->sequence;
        peer->has_retired = true;
    }
    h->source = 0U;
}

static xlink_status_t accept_work(xlink_messenger_t* m, const xlink_msg_t* msg,
                                  const message_metadata_t* meta,
                                  uint32_t now) {
    const bool reliable = (msg->flags & XLINK_F_RELIABLE) != 0U;
    const bool rpc = msg->type == XLINK_REQUEST;
    size_t sub = subscription(&m->config, msg);
    const bool latest = sub < m->config.subscription_count &&
                        m->config.subscriptions[sub].latest_only;
    xlink_delivery_peer_t* peer = NULL;
    if (reliable || latest) {
        xlink_status_t status =
            xlink_delivery_peer(m, msg->source, msg->session, &peer);
        if (status != XLINK_OK) {
            return status;
        }
    }
    size_t slot = m->config.history_count;
    if (reliable) {
        for (size_t i = 0U; i < m->config.history_count; ++i) {
            xlink_history_t* h = &m->history[i];
            if (h->source != 0U &&
                (xlink_due(now, h->expires) ||
                 (m->config.stop_and_wait && h->source == msg->source &&
                  h->session == msg->session && msg->sequence > h->sequence))) {
                /* Stop-and-wait peers start the next reliable operation only
                 * after settling the prior one. Retain a rejection floor even
                 * after its response bytes can be reclaimed. */
                xlink_delivery_retire(m, h);
            }
            if (h->source == 0U) {
                if (slot == m->config.history_count) {
                    slot = i;
                }
            } else if (h->source == msg->source && h->session == msg->session &&
                       h->sequence == msg->sequence) {
                if (h->port != msg->port || h->type != msg->type ||
                    h->flags != msg->flags) {
                    return XLINK_DENIED;
                }
                XLINK_DELIVERY_COUNT(m, duplicates);
                return xlink_delivery_feedback(m, i, now);
            }
        }
        if (peer->has_retired && msg->sequence <= peer->retired_sequence) {
            return XLINK_DUPLICATE;
        }
        if (slot == m->config.history_count) {
            return XLINK_BUSY;
        }
        if (m->next_sequence > UINT16_MAX) {
            return XLINK_EXHAUSTED;
        }
    }
    size_t length = 0U;
    xlink_status_t result;
    if (rpc) {
        uint8_t* reply = m->replies + slot * m->config.max_reply;
        size_t capacity = m->config.max_reply;
        if (peer->limited && peer->max_payload < capacity) {
            capacity = peer->max_payload;
        }
        result = call_service(m, msg, reply, capacity, &length);
        if (xlink_temporary(result)) {
            return result;
        }
        if ((unsigned)result > XLINK_CANCELLED || length > capacity) {
            result = XLINK_IO;
        }
        if (result != XLINK_OK) {
            length = 0U;
        }
    } else {
        result = deliver(m, msg, meta, now, sub);
        if (result != XLINK_OK) {
            return result;
        }
    }
    if (peer != NULL) {
        peer->id = msg->source;
        peer->session = msg->session;
    }
    if (!reliable) {
        return XLINK_OK;
    }
    /* Commit acceptance and the response before handing anything to an
     * egress queue. A lost ACK or full driver must not repeat a side effect. */
    m->history[slot] = (xlink_history_t){
        .source = msg->source,
        .session = msg->session,
        .type = msg->type,
        .sequence = msg->sequence,
        .port = msg->port,
        .flags = msg->flags,
        .peer_index = (uint16_t)(peer - m->peers),
        .reply_sequence = (uint16_t)m->next_sequence++,
        .reply_length = (uint16_t)length,
        .priority = msg->priority,
        .result = (uint8_t)result,
        .expires = now + m->config.history_ms,
    };
    return xlink_delivery_feedback(m, slot, now);
}

xlink_status_t xlink_messaging_receive(void* context, const xlink_msg_t* msg,
                                       uint32_t now) {
    xlink_messenger_t* m = context;
    if (m == NULL || m->config.emit == NULL || msg == NULL ||
        msg->type < XLINK_DATA || msg->type > XLINK_ACK || msg->source == 0U ||
        msg->source > XLINK_UNICAST_MAX || msg->session == 0U ||
        msg->priority > 7U ||
        (msg->flags & ~(XLINK_F_RELIABLE | XLINK_F_SECURE)) != 0U ||
        (msg->payload_len != 0U && msg->payload == NULL) ||
        (msg->extensions_len != 0U && msg->extensions == NULL)) {
        return XLINK_INVALID;
    }
    if (m->working) {
        return XLINK_BUSY;
    }
    if (msg->destination < XLINK_GROUP_MIN &&
        msg->destination != m->config.node) {
        return XLINK_NOT_FOUND;
    }
    const bool reliable = (msg->flags & XLINK_F_RELIABLE) != 0U;
    const bool feedback = msg->type == XLINK_ACK || msg->type == XLINK_RESPONSE;
    if ((msg->destination >= XLINK_GROUP_MIN &&
         (msg->flags != 0U ||
          (msg->type != XLINK_DATA && msg->type != XLINK_EVENT))) ||
        ((msg->type == XLINK_REQUEST || msg->type == XLINK_STREAM) &&
         !reliable) ||
        (msg->type == XLINK_ACK && msg->payload_len != 0U) ||
        (feedback && reliable)) {
        return XLINK_INVALID;
    }
    if (msg->payload_len > m->config.max_payload) {
        return XLINK_NO_SPACE;
    }
#if !XLINK_HAS_PUBSUB
    if (msg->type == XLINK_EVENT) {
        return XLINK_UNSUPPORTED;
    }
#endif
    if (msg->type == XLINK_STREAM) {
        uint32_t offset;
        const uint8_t* bytes;
        size_t length;
        xlink_status_t status =
            xlink_stream_read(msg, &offset, &bytes, &length);
        if (status != XLINK_OK) {
            return status;
        }
    }
    message_metadata_t meta = {0};
    xlink_status_t status = metadata(msg, &meta);
    if (status != XLINK_OK) {
        return status;
    }
    XLINK_DELIVERY_COUNT(m, received);
    m->working = true;
    if (feedback) {
        status = accept_feedback(m, msg, now, meta.result);
    } else {
        status = accept_work(m, msg, &meta, now);
    }
    m->working = false;
    if (status == XLINK_DUPLICATE) {
        XLINK_DELIVERY_COUNT(m, duplicates);
    }
    return status;
}
