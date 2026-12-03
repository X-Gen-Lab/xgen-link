/**
 * \file            delivery.c
 * \brief           Bounded retries and endpoint history for EVENT and RPC
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/messaging/delivery.h>

#include <string.h>

enum { EMPTY, QUEUED, RUNNING, DONE };

typedef struct {
    const void* data;
    size_t size;
} area_t;

_Static_assert(sizeof(xlink_delivery_binding_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_delivery_peer_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_delivery_pending_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_delivery_history_t) <= SIZE_MAX / UINT8_MAX,
               "delivery table exceeds the target size type");

static area_t area(const xlink_delivery_t* state,
                   const xlink_delivery_config_t* c, unsigned i) {
    switch (i) {
        case 0:
            return (area_t){state, sizeof(*state)};
        case 1:
            return (area_t){c, sizeof(*c)};
        case 2:
            return (area_t){c->identity, sizeof(*c->identity)};
        case 3:
            return (area_t){c->peers, c->peer_count * sizeof(*c->peers)};
        case 4:
            return (area_t){c->bindings,
                            c->binding_count * sizeof(*c->bindings)};
        case 5:
            return (area_t){c->pending, c->pending_count * sizeof(*c->pending)};
        case 6:
            return (area_t){c->history, c->history_count * sizeof(*c->history)};
        default:
            break;
    }
    i -= 7U;
    if (i < c->pending_count) {
        return (area_t){c->pending[i].bytes, c->pending[i].capacity};
    }
    i -= c->pending_count;
    const xlink_delivery_history_t* h = &c->history[i / 2U];
    return i % 2U ? (area_t){h->response, h->response_capacity}
                  : (area_t){h->request, h->request_capacity};
}

static bool disjoint(const xlink_delivery_t* state,
                     const xlink_delivery_config_t* c) {
    unsigned count = 7U + c->pending_count + 2U * c->history_count;
    for (unsigned i = 0; i < count; ++i) {
        area_t a = area(state, c, i);
        uintptr_t p = (uintptr_t)a.data;
        if (!a.size) {
            continue;
        }
        if (!p || a.size - 1U > UINTPTR_MAX - p) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            area_t b = area(state, c, j);
            uintptr_t q = (uintptr_t)b.data;
            if (b.size && (p <= q ? q - p < a.size : p - q < b.size)) {
                return false;
            }
        }
    }
    return true;
}

static bool fits(const xlink_delivery_history_t* h,
                 const xlink_delivery_binding_t* b) {
    return h->request_capacity >= b->max_request &&
           h->response_capacity >= b->max_response;
}

static xlink_status_t validate_binding(const xlink_delivery_config_t* c,
                                       unsigned index) {
    const xlink_delivery_binding_t* b = &c->bindings[index];
    if (b->peer >= c->peer_count || !b->local_endpoint || !b->peer_endpoint ||
        b->traffic_class > 3 || b->feedback_class > 3 ||
        (b->incoming ? (!b->receive || b->complete)
                     : (!b->complete || b->receive))) {
        return XLINK_INVALID;
    }
    switch (b->kind) {
        case XLINK_CANONICAL_EVENT:
            if (b->max_response ||
                (b->ack_stage != XLINK_CANONICAL_RECEIVED &&
                 b->ack_stage != XLINK_CANONICAL_DELIVERED)) {
                return XLINK_INVALID;
            }
            break;
        case XLINK_CANONICAL_REQUEST:
            if (b->ack_stage) {
                return XLINK_INVALID;
            }
            break;
        default:
            return XLINK_UNSUPPORTED;
    }
    for (unsigned j = 0; j < index; ++j) {
        const xlink_delivery_binding_t* p = &c->bindings[j];
        if (p->kind == b->kind && p->peer == b->peer &&
            p->local_endpoint == b->local_endpoint &&
            p->peer_endpoint == b->peer_endpoint &&
            p->incoming == b->incoming) {
            return XLINK_DUPLICATE;
        }
    }
    if (b->incoming) {
        for (unsigned i = 0; i < c->history_count; ++i) {
            if (fits(&c->history[i], b)) {
                return XLINK_OK;
            }
        }
    } else {
        for (unsigned i = 0; i < c->pending_count; ++i) {
            if (c->pending[i].capacity >= b->max_request) {
                return XLINK_OK;
            }
        }
    }
    return XLINK_NO_SPACE;
}

xlink_status_t xlink_delivery_init(xlink_delivery_t* state,
                                   const xlink_delivery_config_t* c,
                                   uint64_t now) {
    if (!state || !c || !c->node || !c->domain || !c->generation ||
        !c->identity || !c->send || !c->bindings || !c->binding_count ||
        !c->peers || !c->peer_count || (c->pending_count && !c->pending) ||
        (c->history_count && !c->history) || !c->retry_us || !c->max_attempts ||
        !c->residence_us || c->result_hold_us < c->residence_us) {
        return XLINK_INVALID;
    }
    if (state->config) {
        return XLINK_BUSY;
    }
    if (!disjoint(state, c)) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < c->peer_count; ++i) {
        const xlink_delivery_peer_t* p = &c->peers[i];
        if (!p->node || !p->generation || p->node == c->node) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (p->node == c->peers[j].node) {
                return XLINK_DUPLICATE;
            }
        }
    }
    for (unsigned i = 0; i < c->binding_count; ++i) {
        xlink_status_t result = validate_binding(c, i);
        if (result != XLINK_OK) {
            return result;
        }
    }
    for (unsigned i = 0; i < c->pending_count; ++i) {
        c->pending[i].active = false;
    }
    for (unsigned i = 0; i < c->history_count; ++i) {
        c->history[i].phase = EMPTY;
    }
    *state = (xlink_delivery_t){.config = c, .now_us = now};
    return XLINK_OK;
}

static xlink_status_t enter(xlink_delivery_t* state, uint64_t now) {
    if (!state || !state->config || now < state->now_us) {
        return XLINK_INVALID;
    }
    if (state->calling) {
        return XLINK_BUSY;
    }
    state->now_us = now;
    return XLINK_OK;
}

static uint64_t add(uint64_t now, uint64_t delta) {
    return delta > UINT64_MAX - now ? UINT64_MAX : now + delta;
}

static void copy(uint8_t* out, const uint8_t* in, uint16_t size) {
    if (size) {
        memmove(out, in, size);
    }
}

xlink_status_t xlink_delivery_submit(xlink_delivery_t* state, uint8_t binding,
                                     const uint8_t* payload, uint16_t size,
                                     uint64_t deadline, uint64_t now,
                                     xlink_delivery_token_t* out) {
    xlink_status_t result = enter(state, now);
    if (result != XLINK_OK) {
        return result;
    }
    const xlink_delivery_config_t* c = state->config;
    if (!out || (size && !payload) || binding >= c->binding_count) {
        return XLINK_INVALID;
    }
    const xlink_delivery_binding_t* b = &c->bindings[binding];
    if (b->incoming || size > b->max_request) {
        return XLINK_DENIED;
    }
    if (deadline <= now) {
        return XLINK_TIMEOUT;
    }
    for (unsigned i = 0; i < c->pending_count; ++i) {
        xlink_delivery_pending_t* p = &c->pending[i];
        if (p->active || p->capacity < b->max_request) {
            continue;
        }
        uint64_t message, tx = 0;
        result = xlink_messaging_claim(
            c->identity, &message,
            b->kind == XLINK_CANONICAL_REQUEST ? &tx : NULL);
        if (result != XLINK_OK) {
            return result;
        }
        copy(p->bytes, payload, size);
        p->message = message;
        p->transaction = tx;
        p->binding = binding;
        p->size = size;
        p->deadline_us = deadline;
        p->due_us = now;
        p->attempts = 0;
        p->active = true;
        *out = (xlink_delivery_token_t){c->generation, message};
        return XLINK_OK;
    }
    return XLINK_BUSY;
}

static void settle(xlink_delivery_t* state, xlink_delivery_pending_t* p,
                   xlink_status_t result, uint8_t code, const uint8_t* bytes,
                   uint16_t size) {
    const xlink_delivery_config_t* c = state->config;
    const xlink_delivery_binding_t* b = &c->bindings[p->binding];
    xlink_delivery_token_t token = {c->generation, p->message};
    p->active = false;
    bool calling = state->calling;
    state->calling = true;
    b->complete(b->context, token, result, code, bytes, size);
    state->calling = calling;
}

static bool retired(const xlink_delivery_history_t* h, uint64_t now) {
    return h->phase == EMPTY ||
           (h->phase != RUNNING && now > h->retain_until_us);
}

static void queue_feedback(xlink_delivery_history_t* h, uint64_t now) {
    if (h->feedback_valid) {
        if (!h->feedback) {
            h->feedback_due_us = now;
        }
        h->feedback = true;
    }
}

static xlink_status_t ingress_work(xlink_delivery_t* state, uint8_t binding,
                                   const xlink_canonical_record_t* r,
                                   uint64_t now) {
    const xlink_delivery_config_t* c = state->config;
    const xlink_delivery_binding_t* b = &c->bindings[binding];
    bool rpc = r->kind == XLINK_CANONICAL_REQUEST;
    uint64_t message =
        rpc ? r->identity.rpc.message_id : r->identity.event.message_id;
    uint64_t tx = rpc ? r->identity.rpc.transaction_id : 0;
    if (r->payload_size > b->max_request || r->code ||
        (rpc && r->identity.rpc.requester_generation != r->source_generation)) {
        return XLINK_DENIED;
    }
    xlink_delivery_history_t* free = NULL;
    for (unsigned i = 0; i < c->history_count; ++i) {
        xlink_delivery_history_t* h = &c->history[i];
        if (retired(h, now)) {
            if (!free && fits(h, b)) {
                free = h;
            }
            continue;
        }
        const xlink_delivery_binding_t* prior = &c->bindings[h->binding];
        if (prior->peer != b->peer ||
            (h->message != message &&
             !(rpc && prior->kind == r->kind && h->transaction == tx))) {
            continue;
        }
        if (h->binding != binding || h->message != message ||
            h->transaction != tx || h->request_size != r->payload_size ||
            (h->request_size &&
             memcmp(h->request, r->payload, h->request_size))) {
            return XLINK_DENIED;
        }
        queue_feedback(h, now);
        return XLINK_DUPLICATE;
    }
    if (!free) {
        return XLINK_BUSY;
    }
    if (now == UINT64_MAX) {
        return XLINK_EXHAUSTED;
    }
    uint64_t feedback_id;
    xlink_status_t result =
        xlink_messaging_claim(c->identity, &feedback_id, NULL);
    if (result != XLINK_OK) {
        return result;
    }
    copy(free->request, r->payload, r->payload_size);
    free->request_size = r->payload_size;
    free->response_size = 0;
    free->message = message;
    free->transaction = tx;
    free->feedback_id = feedback_id;
    free->binding = binding;
    free->deliver_due_us = now;
    free->retain_until_us =
        add(now, (uint64_t)c->retry_span_us + c->residence_us);
    free->phase = QUEUED;
    free->code = b->ack_stage;
    free->feedback = false;
    free->feedback_valid = !rpc && b->ack_stage == XLINK_CANONICAL_RECEIVED;
    queue_feedback(free, now);
    return XLINK_OK;
}

static xlink_status_t ingress_feedback(xlink_delivery_t* state, uint8_t binding,
                                       const xlink_canonical_record_t* r,
                                       uint64_t now) {
    const xlink_delivery_config_t* c = state->config;
    const xlink_delivery_binding_t* b = &c->bindings[binding];
    bool ack = r->kind == XLINK_CANONICAL_ACK;
    if (r->payload_size > b->max_response ||
        (ack && (r->code != XLINK_CANONICAL_RECEIVED &&
                 r->code != XLINK_CANONICAL_DELIVERED)) ||
        (!ack && r->identity.rpc.requester_generation != c->generation)) {
        return XLINK_DENIED;
    }
    for (unsigned i = 0; i < c->pending_count; ++i) {
        xlink_delivery_pending_t* p = &c->pending[i];
        if (!p->active || !p->attempts || p->binding != binding ||
            (ack ? p->message != r->identity.ack.reference
                 : p->transaction != r->identity.rpc.transaction_id)) {
            continue;
        }
        if (now >= p->deadline_us) {
            return XLINK_TIMEOUT;
        }
        if (!ack || r->code >= b->ack_stage) {
            settle(state, p, XLINK_OK, r->code, r->payload, r->payload_size);
        }
        return XLINK_OK;
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_delivery_ingress(xlink_delivery_t* state,
                                      const xlink_canonical_record_t* r,
                                      uint64_t now) {
    xlink_status_t result = enter(state, now);
    if (result != XLINK_OK) {
        return result;
    }
    if (!r || (r->payload_size && !r->payload)) {
        return XLINK_INVALID;
    }
    const xlink_delivery_config_t* c = state->config;
    if (r->domain != c->domain || r->destination != c->node ||
        r->target_generation != c->generation) {
        return XLINK_DENIED;
    }
    bool feedback =
        r->kind == XLINK_CANONICAL_ACK || r->kind == XLINK_CANONICAL_RESPONSE;
    uint8_t work_kind = r->kind;
    if (feedback) {
        work_kind = r->kind == XLINK_CANONICAL_ACK ? XLINK_CANONICAL_EVENT
                                                   : XLINK_CANONICAL_REQUEST;
    } else if (work_kind != XLINK_CANONICAL_EVENT &&
               work_kind != XLINK_CANONICAL_REQUEST) {
        return XLINK_UNSUPPORTED;
    }
    for (unsigned i = 0; i < c->binding_count; ++i) {
        const xlink_delivery_binding_t* b = &c->bindings[i];
        const xlink_delivery_peer_t* peer = &c->peers[b->peer];
        if (b->incoming == feedback || b->kind != work_kind ||
            r->source != peer->node || r->source_endpoint != b->peer_endpoint ||
            r->destination_endpoint != b->local_endpoint) {
            continue;
        }
        if (r->source_generation != peer->generation ||
            r->traffic_class !=
                (feedback ? b->feedback_class : b->traffic_class)) {
            return XLINK_DENIED;
        }
        return feedback ? ingress_feedback(state, (uint8_t)i, r, now)
                        : ingress_work(state, (uint8_t)i, r, now);
    }
    return XLINK_DENIED;
}

static void mark_done(const xlink_delivery_config_t* c,
                      xlink_delivery_history_t* h, uint64_t now) {
    uint64_t hold = add(now, c->result_hold_us);
    if (hold > h->retain_until_us) {
        h->retain_until_us = hold;
    }
    h->phase = DONE;
    queue_feedback(h, now);
}

xlink_status_t xlink_delivery_resolve(xlink_delivery_t* state,
                                      xlink_delivery_token_t token,
                                      uint8_t outcome, const uint8_t* result,
                                      uint16_t size, uint64_t now) {
    xlink_status_t status = enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (size && !result) {
        return XLINK_INVALID;
    }
    const xlink_delivery_config_t* c = state->config;
    if (token.generation != c->generation) {
        return XLINK_NOT_FOUND;
    }
    for (unsigned i = 0; i < c->history_count; ++i) {
        xlink_delivery_history_t* h = &c->history[i];
        if (h->phase != RUNNING || h->feedback_id != token.id) {
            continue;
        }
        if (size > c->bindings[h->binding].max_response) {
            return XLINK_NO_SPACE;
        }
        copy(h->response, result, size);
        h->response_size = size;
        h->code = outcome;
        h->feedback_valid = true;
        mark_done(c, h, now);
        return XLINK_OK;
    }
    return XLINK_NOT_FOUND;
}

xlink_status_t xlink_delivery_cancel(xlink_delivery_t* state,
                                     xlink_delivery_token_t token,
                                     uint64_t now) {
    xlink_status_t result = enter(state, now);
    if (result != XLINK_OK) {
        return result;
    }
    const xlink_delivery_config_t* c = state->config;
    if (token.generation != c->generation) {
        return XLINK_NOT_FOUND;
    }
    for (unsigned i = 0; i < c->pending_count; ++i) {
        xlink_delivery_pending_t* p = &c->pending[i];
        if (p->active && p->message == token.id) {
            settle(state, p,
                   now < p->deadline_us ? XLINK_CANCELLED : XLINK_TIMEOUT, 0,
                   NULL, 0);
            return XLINK_OK;
        }
    }
    return XLINK_NOT_FOUND;
}

static xlink_canonical_record_t outgoing(const xlink_delivery_config_t* c,
                                         const xlink_delivery_binding_t* b,
                                         bool feedback) {
    const xlink_delivery_peer_t* peer = &c->peers[b->peer];
    return (xlink_canonical_record_t){
        .source_generation = c->generation,
        .target_generation = peer->generation,
        .domain = c->domain,
        .source = c->node,
        .destination = peer->node,
        .source_endpoint = b->local_endpoint,
        .destination_endpoint = b->peer_endpoint,
        .traffic_class = feedback ? b->feedback_class : b->traffic_class,
    };
}

static bool retry_possible(const xlink_delivery_config_t* c,
                           const xlink_delivery_pending_t* p, uint64_t now) {
    return p->attempts < c->max_attempts &&
           (!p->attempts ||
            (p->due_us <= p->retry_until_us && now <= p->retry_until_us));
}

static bool step_pending(xlink_delivery_t* state, xlink_delivery_pending_t* p,
                         uint64_t now) {
    if (!p->active) {
        return false;
    }
    if (now >= p->deadline_us) {
        settle(state, p, XLINK_TIMEOUT, 0, NULL, 0);
        return true;
    }
    const xlink_delivery_config_t* c = state->config;
    if (now < p->due_us || !retry_possible(c, p, now)) {
        return false;
    }
    const xlink_delivery_binding_t* b = &c->bindings[p->binding];
    xlink_canonical_record_t r = outgoing(c, b, false);
    r.kind = b->kind;
    r.payload = p->bytes;
    r.payload_size = p->size;
    if (r.kind == XLINK_CANONICAL_EVENT) {
        r.identity.event.message_id = p->message;
    } else {
        r.identity.rpc =
            (xlink_canonical_rpc_t){p->message, c->generation, p->transaction};
    }
    uint64_t expiry = add(now, c->residence_us);
    if (expiry > p->deadline_us) {
        expiry = p->deadline_us;
    }
    xlink_status_t status = c->send(c->send_context, &r, expiry);
    if (status == XLINK_OK) {
        if (!p->attempts) {
            p->retry_until_us = add(now, c->retry_span_us);
        }
        ++p->attempts;
    } else if (status != XLINK_BUSY) {
        settle(state, p, status, 0, NULL, 0);
    }
    p->due_us = add(now, c->retry_us);
    return true;
}

static void send_feedback(const xlink_delivery_config_t* c,
                          const xlink_delivery_binding_t* b,
                          xlink_delivery_history_t* h, uint64_t now) {
    xlink_canonical_record_t r = outgoing(c, b, true);
    r.code = h->code;
    if (b->kind == XLINK_CANONICAL_EVENT) {
        r.kind = XLINK_CANONICAL_ACK;
        r.identity.ack.message_id = h->feedback_id;
        r.identity.ack.reference = h->message;
    } else {
        r.kind = XLINK_CANONICAL_RESPONSE;
        r.identity.rpc = (xlink_canonical_rpc_t){
            h->feedback_id, r.target_generation, h->transaction};
        r.payload = h->response;
        r.payload_size = h->response_size;
    }
    uint64_t expiry = add(now, c->residence_us);
    h->feedback =
        now < expiry && c->send(c->send_context, &r, expiry) == XLINK_BUSY;
    h->feedback_due_us = add(now, c->retry_us);
}

static bool step_history(const xlink_delivery_config_t* c,
                         xlink_delivery_history_t* h, uint64_t now) {
    if (retired(h, now)) {
        h->phase = EMPTY;
        return false;
    }
    const xlink_delivery_binding_t* b = &c->bindings[h->binding];
    bool ready = h->phase == QUEUED && now >= h->deliver_due_us;
    /* A busy egress and a busy endpoint have separate wakeups. Favor the
     * older wakeup so repeated feedback backpressure cannot starve adoption. */
    if (h->feedback && now >= h->feedback_due_us &&
        (!ready || h->feedback_due_us <= h->deliver_due_us)) {
        send_feedback(c, b, h, now);
        return true;
    }
    if (!ready) {
        return false;
    }
    xlink_delivery_token_t token = {c->generation, h->feedback_id};
    xlink_status_t status =
        b->receive(b->context, token, h->request, h->request_size);
    if (status == XLINK_BUSY) {
        h->deliver_due_us = add(now, c->retry_us);
    } else if (b->kind == XLINK_CANONICAL_REQUEST && status == XLINK_OK) {
        h->phase = RUNNING;
    } else {
        if (b->kind == XLINK_CANONICAL_REQUEST) {
            h->code = (uint8_t)status;
            h->feedback_valid = true;
        } else if (b->ack_stage == XLINK_CANONICAL_DELIVERED) {
            h->feedback_valid = status == XLINK_OK;
        }
        mark_done(c, h, now);
    }
    return true;
}

xlink_status_t xlink_delivery_step(xlink_delivery_t* state, uint64_t now,
                                   size_t budget, size_t* worked) {
    if (!worked) {
        return XLINK_INVALID;
    }
    *worked = 0;
    xlink_status_t result = enter(state, now);
    if (result != XLINK_OK) {
        return result;
    }
    const xlink_delivery_config_t* c = state->config;
    unsigned count = (unsigned)c->pending_count + c->history_count;
    state->calling = true;
    for (unsigned seen = 0; seen < count && *worked < budget; ++seen) {
        unsigned index = state->cursor;
        state->cursor = (uint16_t)(index + 1U == count ? 0U : index + 1U);
        bool work =
            index < c->pending_count
                ? step_pending(state, &c->pending[index], now)
                : step_history(c, &c->history[index - c->pending_count], now);
        if (work) {
            ++*worked;
        }
    }
    state->calling = false;
    return XLINK_OK;
}

static void consider(uint64_t candidate, uint64_t* earliest, bool* found) {
    if (!*found || candidate < *earliest) {
        *earliest = candidate;
        *found = true;
    }
}

xlink_status_t xlink_delivery_next(const xlink_delivery_t* state, uint64_t now,
                                   uint64_t* wake) {
    if (!state || !state->config || !wake || now < state->now_us) {
        return XLINK_INVALID;
    }
    if (state->calling) {
        return XLINK_BUSY;
    }
    const xlink_delivery_config_t* c = state->config;
    uint64_t earliest = UINT64_MAX;
    bool found = false;
    for (unsigned i = 0; i < c->pending_count; ++i) {
        const xlink_delivery_pending_t* p = &c->pending[i];
        if (p->active) {
            consider(p->deadline_us, &earliest, &found);
            if (retry_possible(c, p, now)) {
                consider(p->due_us, &earliest, &found);
            }
        }
    }
    for (unsigned i = 0; i < c->history_count; ++i) {
        const xlink_delivery_history_t* h = &c->history[i];
        if (retired(h, now)) {
            continue;
        }
        if (h->phase == QUEUED && h->deliver_due_us <= h->retain_until_us) {
            consider(h->deliver_due_us, &earliest, &found);
        }
        if (h->feedback &&
            (h->phase == RUNNING || h->feedback_due_us <= h->retain_until_us)) {
            consider(h->feedback_due_us, &earliest, &found);
        }
    }
    if (!found) {
        return XLINK_NOT_FOUND;
    }
    *wake = earliest <= now ? now : earliest;
    return XLINK_OK;
}

static xlink_status_t retire(xlink_delivery_t* state, unsigned peer,
                             uint64_t now) {
    const xlink_delivery_config_t* c = state->config;
    bool all = peer == c->peer_count;
    for (unsigned i = 0; i < c->history_count; ++i) {
        xlink_delivery_history_t* h = &c->history[i];
        if (h->phase == RUNNING &&
            (all || peer == c->bindings[h->binding].peer)) {
            return XLINK_BUSY;
        }
    }
    for (unsigned i = 0; i < c->history_count; ++i) {
        xlink_delivery_history_t* h = &c->history[i];
        if (h->phase != EMPTY &&
            (all || peer == c->bindings[h->binding].peer)) {
            h->phase = EMPTY;
        }
    }
    for (unsigned i = 0; i < c->pending_count; ++i) {
        xlink_delivery_pending_t* p = &c->pending[i];
        if (p->active && (all || peer == c->bindings[p->binding].peer)) {
            settle(state, p,
                   now < p->deadline_us ? XLINK_CANCELLED : XLINK_TIMEOUT, 0,
                   NULL, 0);
        }
    }
    return XLINK_OK;
}

xlink_status_t xlink_delivery_rebind_peer(xlink_delivery_t* state, uint8_t peer,
                                          uint64_t generation, uint64_t now) {
    xlink_status_t result = enter(state, now);
    if (result != XLINK_OK) {
        return result;
    }
    const xlink_delivery_config_t* c = state->config;
    if (peer >= c->peer_count || generation <= c->peers[peer].generation) {
        return XLINK_DENIED;
    }
    result = retire(state, peer, now);
    if (result == XLINK_OK) {
        c->peers[peer].generation = generation;
    }
    return result;
}

xlink_status_t xlink_delivery_close(xlink_delivery_t* state, uint64_t now) {
    xlink_status_t result = enter(state, now);
    if (result == XLINK_OK) {
        result = retire(state, state->config->peer_count, now);
        if (result == XLINK_OK) {
            state->config = NULL;
        }
    }
    return result;
}
