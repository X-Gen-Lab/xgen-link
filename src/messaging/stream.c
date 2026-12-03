/**
 * \file            stream.c
 * \brief           Absolute credit and stop-and-wait stream recovery
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/messaging/stream.h>

#include <string.h>

static uint64_t after(uint64_t now, uint32_t duration) {
    return duration > UINT64_MAX - now ? UINT64_MAX : now + duration;
}

static xlink_status_t ready(const xlink_stream_t* s) {
    if (!s || !s->config) {
        return XLINK_INVALID;
    }
    return s->in_callback ? XLINK_BUSY : XLINK_OK;
}

static bool running(const xlink_stream_t* s) {
    return s->phase == XLINK_STREAM_OPENING ||
           s->phase == XLINK_STREAM_ACTIVE ||
           s->phase == XLINK_STREAM_FINISHING;
}

static uint64_t last_idle(const xlink_stream_config_t* c) {
    /* Reserve the inclusive replay window and its exclusive cleanup point. */
    return UINT64_MAX - c->history_us - 1U;
}

static void renew(xlink_stream_t* s, uint64_t now) {
    s->idle_at = after(now, s->config->idle_us);
    if (s->idle_at > last_idle(s->config)) {
        s->idle_at = last_idle(s->config);
    }
}

static void terminal(xlink_stream_t* s, uint8_t phase, xlink_status_t result,
                     uint64_t now) {
    s->phase = phase;
    s->outcome = result;
    s->queued = false;
    s->history_through = after(now, s->config->history_us);
}

static void stage(xlink_stream_t* s, uint8_t code, uint64_t id, uint32_t next,
                  uint32_t limit, uint64_t now) {
    s->code = code;
    s->send_id = id;
    s->advertised_next = next;
    s->advertised_limit = limit;
    s->queued = true;
    s->attempts = 0U;
    s->due_at = now;
}

static xlink_status_t claim(xlink_stream_t* s, uint64_t* out) {
    return xlink_messaging_claim(s->config->identity, out, NULL);
}

static xlink_status_t reserve(xlink_stream_t* s) {
    if (s->reserved) {
        return XLINK_OK;
    }
    xlink_status_t status = claim(s, &s->reserved_id);
    s->reserved = status == XLINK_OK;
    return status;
}

static void fail(xlink_stream_t* s, xlink_status_t result, uint64_t now,
                 bool notify_remote) {
    terminal(s, XLINK_STREAM_STOPPED, result, now);
    if (notify_remote && reserve(s) == XLINK_OK) {
        stage(s, XLINK_CANONICAL_STREAM_ABORT, s->reserved_id, 0, 0, now);
    }
    s->reserved = false;
}

static uint64_t expires(const xlink_stream_t* s) {
    if (!s->config->receive && s->queued &&
        s->attempts == s->config->max_attempts && s->due_at < s->idle_at) {
        return s->due_at;
    }
    return s->idle_at;
}

static bool expire(xlink_stream_t* s, uint64_t now) {
    if (!running(s)) {
        return false;
    }
    uint64_t end = expires(s);
    if (now < end) {
        return false;
    }
    fail(s, XLINK_TIMEOUT, end, now <= after(end, s->config->history_us));
    return true;
}

static xlink_status_t checking(xlink_stream_t* s, uint64_t now) {
    xlink_status_t status = ready(s);
    if (status != XLINK_OK) {
        return status;
    }
    expire(s, now);
    return s->phase == XLINK_STREAM_STOPPED ? s->outcome : XLINK_OK;
}

static bool address_valid(const xlink_stream_peer_t* p) {
    return p->generation && p->node && p->endpoint;
}

xlink_status_t xlink_stream_init(xlink_stream_t* s,
                                 const xlink_stream_config_t* c) {
    if (!s || !c || !c->identity || !c->send || !c->buffer || !c->domain ||
        !address_valid(&c->local) || !address_valid(&c->remote) ||
        c->local.node == c->remote.node || c->traffic_class > 3U ||
        !c->max_block || c->max_block > c->window ||
        c->initial_credit > c->window || c->resume_offset > c->total ||
        !c->retry_us || c->retry_us >= c->idle_us || !c->residence_us ||
        !c->max_attempts ||
        c->history_us < (uint64_t)c->idle_us + c->residence_us ||
        (c->receive && (!c->receive->write || !c->receive->finish))) {
        return XLINK_INVALID;
    }
    if (s->config) {
        return XLINK_BUSY;
    }
    *s = (xlink_stream_t){
        .config = c, .next = c->resume_offset, .limit = c->resume_offset};
    return XLINK_OK;
}

xlink_status_t xlink_stream_open(xlink_stream_t* s, uint64_t now_us) {
    xlink_status_t status = checking(s, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    if (s->config->receive || s->phase != XLINK_STREAM_IDLE) {
        return XLINK_DENIED;
    }
    if (now_us >= last_idle(s->config)) {
        return XLINK_EXHAUSTED;
    }
    uint64_t id;
    status = claim(s, &id);
    if (status == XLINK_OK) {
        s->phase = XLINK_STREAM_OPENING;
        renew(s, now_us);
        stage(s, XLINK_CANONICAL_STREAM_OPEN, id, s->next, s->config->total,
              now_us);
    }
    return status;
}

static bool pending_data(const xlink_stream_t* s) {
    return s->code == XLINK_CANONICAL_STREAM_DATA;
}

xlink_status_t xlink_stream_write(xlink_stream_t* s, const uint8_t* data,
                                  uint16_t size, uint64_t now_us) {
    xlink_status_t status = checking(s, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_stream_config_t* c = s->config;
    if (!data || !size || size > c->max_block) {
        return XLINK_INVALID;
    }
    if (c->receive || s->phase != XLINK_STREAM_ACTIVE) {
        return s->phase == XLINK_STREAM_OPENING ? XLINK_BUSY : XLINK_DENIED;
    }
    if (pending_data(s)) {
        return XLINK_BUSY;
    }
    if (size > c->total - s->next) {
        return XLINK_NO_SPACE;
    }
    if (size > s->limit - s->next && s->queued) {
        return XLINK_BUSY;
    }
    uint64_t id;
    status = claim(s, &id);
    if (status != XLINK_OK) {
        return status;
    }
    if (size > s->limit - s->next) {
        stage(s, XLINK_CANONICAL_STREAM_PROBE, id, 0, 0, now_us);
        return XLINK_BUSY;
    }
    memcpy(c->buffer, data, size);
    s->block_size = size;
    stage(s, XLINK_CANONICAL_STREAM_DATA, id, s->next, 0, now_us);
    return XLINK_OK;
}

static xlink_status_t feedback(xlink_stream_t* s, uint8_t code, uint32_t next,
                               uint32_t limit, uint64_t now) {
    if (s->code == code && s->advertised_next == next &&
        s->advertised_limit == limit) {
        if (!s->queued) {
            s->due_at = now;
            s->queued = true;
        }
        return XLINK_OK;
    }
    uint64_t id;
    xlink_status_t status = claim(s, &id);
    if (status == XLINK_OK) {
        stage(s, code, id, next, limit, now);
    }
    return status;
}

xlink_status_t xlink_stream_grant(xlink_stream_t* s, uint32_t limit,
                                  uint64_t now_us) {
    xlink_status_t status = checking(s, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_stream_config_t* c = s->config;
    if (!c->receive || s->phase != XLINK_STREAM_ACTIVE || limit < s->limit ||
        limit > c->total || limit - s->next > c->window) {
        return XLINK_DENIED;
    }
    if (limit == s->limit) {
        return XLINK_OK;
    }
    status = feedback(s, XLINK_CANONICAL_STREAM_ACK, s->next, limit, now_us);
    if (status == XLINK_OK) {
        s->limit = limit;
        renew(s, now_us);
    }
    return status;
}

xlink_status_t xlink_stream_finish(xlink_stream_t* s, uint64_t now_us) {
    xlink_status_t status = checking(s, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    if (s->config->receive || s->phase != XLINK_STREAM_ACTIVE) {
        return XLINK_DENIED;
    }
    if (s->next != s->config->total || pending_data(s)) {
        return XLINK_BUSY;
    }
    uint64_t id;
    status = claim(s, &id);
    if (status == XLINK_OK) {
        s->phase = XLINK_STREAM_FINISHING;
        stage(s, XLINK_CANONICAL_STREAM_FIN, id, s->next, 0, now_us);
    }
    return status;
}

xlink_status_t xlink_stream_cancel(xlink_stream_t* s, uint64_t now_us) {
    xlink_status_t status = ready(s);
    if (status != XLINK_OK) {
        return status;
    }
    if (expire(s, now_us)) {
        return XLINK_TIMEOUT;
    }
    if (s->phase == XLINK_STREAM_FINISHED || s->phase == XLINK_STREAM_STOPPED) {
        return XLINK_DENIED;
    }
    fail(s, XLINK_CANCELLED, now_us, running(s));
    if (s->idle_at == 0) {
        s->history_through = 0;
    }
    return XLINK_OK;
}

static bool matching(const xlink_stream_config_t* c,
                     const xlink_canonical_record_t* r) {
    return r->kind == XLINK_CANONICAL_STREAM && r->domain == c->domain &&
           r->traffic_class == c->traffic_class &&
           r->source_generation == c->remote.generation &&
           r->target_generation == c->local.generation &&
           r->source == c->remote.node && r->destination == c->local.node &&
           r->source_endpoint == c->remote.endpoint &&
           r->destination_endpoint == c->local.endpoint &&
           r->identity.stream.stream_id == c->stream_id;
}

static xlink_status_t ack(xlink_stream_t* s, uint32_t next, uint32_t limit,
                          uint64_t now) {
    if (next > limit || limit > s->config->total ||
        limit - next > s->config->window || s->phase == XLINK_STREAM_IDLE) {
        return XLINK_DENIED;
    }
    if (s->phase == XLINK_STREAM_OPENING) {
        if (next != s->next || !s->attempts) {
            return XLINK_DENIED;
        }
        s->phase = XLINK_STREAM_ACTIVE;
        s->queued = false;
        renew(s, now);
    }
    if (next < s->next) {
        return XLINK_OK;
    }
    if (next > s->next) {
        if (!pending_data(s) || !s->attempts ||
            next - s->next != s->block_size) {
            return XLINK_DENIED;
        }
        s->next = next;
        s->block_size = 0U;
        s->queued = false;
        s->code = 0U;
        renew(s, now);
    }
    if (limit > s->limit) {
        s->limit = limit;
        if (s->code == XLINK_CANONICAL_STREAM_PROBE) {
            s->queued = false;
        }
        renew(s, now);
    }
    return XLINK_OK;
}

static xlink_status_t accept_open(xlink_stream_t* s, uint32_t offset,
                                  uint32_t total, uint64_t now) {
    const xlink_stream_config_t* c = s->config;
    if (offset != c->resume_offset || total != c->total) {
        return XLINK_DENIED;
    }
    if (s->phase == XLINK_STREAM_ACTIVE) {
        return feedback(s, XLINK_CANONICAL_STREAM_ACK, s->next, s->limit, now);
    }
    if (s->phase != XLINK_STREAM_IDLE) {
        return XLINK_DENIED;
    }
    if (now >= last_idle(c)) {
        return XLINK_EXHAUSTED;
    }
    uint32_t credit = c->initial_credit;
    if (credit > total - offset) {
        credit = total - offset;
    }
    uint32_t limit = offset + credit;
    xlink_status_t status =
        feedback(s, XLINK_CANONICAL_STREAM_ACK, offset, limit, now);
    if (status == XLINK_OK) {
        s->phase = XLINK_STREAM_ACTIVE;
        s->limit = limit;
        renew(s, now);
    }
    return status;
}

static xlink_status_t write_block(xlink_stream_t* s, uint32_t offset,
                                  const uint8_t* data, uint16_t size,
                                  uint64_t now) {
    const xlink_stream_config_t* c = s->config;
    if (s->phase != XLINK_STREAM_ACTIVE || !data || !size ||
        size > c->max_block || offset > c->total || size > c->total - offset) {
        return XLINK_DENIED;
    }
    uint32_t end = offset + size;
    if (offset != s->next) {
        /* Compare the portion of an old block still present in the retained
         * window. The sink never sees duplicates, holes or partial overlaps. */
        uint32_t retained = s->next - s->block_size;
        uint32_t start = offset > retained ? offset : retained;
        uint32_t stop = end < s->next ? end : s->next;
        if (start < stop &&
            memcmp(c->buffer + (size_t)(start - retained),
                   data + (size_t)(start - offset), (size_t)(stop - start))) {
            return XLINK_CORRUPT;
        }
        return feedback(s, XLINK_CANONICAL_STREAM_ACK, s->next, s->limit, now);
    }
    if (end > s->limit) {
        return XLINK_DENIED;
    }
    /* Reserve the feedback identity before making a storage effect visible. */
    xlink_status_t status = reserve(s);
    if (status != XLINK_OK) {
        return status;
    }
    s->in_callback = true;
    status = c->receive->write(c->receive_context, offset, data, size);
    s->in_callback = false;
    if (status == XLINK_OK) {
        s->reserved = false;
        memcpy(c->buffer, data, size);
        s->block_size = size;
        s->next = end;
        renew(s, now);
        stage(s, XLINK_CANONICAL_STREAM_ACK, s->reserved_id, end, s->limit,
              now);
    } else if (status != XLINK_BUSY) {
        fail(s, status, now, true);
    }
    return status;
}

static xlink_status_t accept_fin(xlink_stream_t* s, uint32_t end,
                                 uint64_t now) {
    if (end != s->config->total || s->next != end) {
        return XLINK_DENIED;
    }
    if (s->phase == XLINK_STREAM_FINISHED && now <= s->history_through) {
        return feedback(s, XLINK_CANONICAL_STREAM_FIN_ACK, end, 0, now);
    }
    if (s->phase != XLINK_STREAM_ACTIVE) {
        return XLINK_DENIED;
    }
    xlink_status_t status = reserve(s);
    if (status != XLINK_OK) {
        return status;
    }
    s->in_callback = true;
    status = s->config->receive->finish(s->config->receive_context, end);
    s->in_callback = false;
    if (status == XLINK_OK) {
        s->reserved = false;
        terminal(s, XLINK_STREAM_FINISHED, XLINK_OK, now);
        stage(s, XLINK_CANONICAL_STREAM_FIN_ACK, s->reserved_id, end, 0, now);
    } else if (status != XLINK_BUSY) {
        fail(s, status, now, true);
    }
    return status;
}

xlink_status_t xlink_stream_accept(xlink_stream_t* s,
                                   const xlink_canonical_record_t* r,
                                   uint64_t now_us) {
    xlink_status_t status = ready(s);
    if (status != XLINK_OK) {
        return status;
    }
    if (!r || !matching(s->config, r)) {
        return XLINK_DENIED;
    }
    uint32_t offset = r->identity.stream.offset;
    uint32_t limit = r->identity.stream.limit;
    uint8_t code = r->code;
    if (r->payload_size && code != XLINK_CANONICAL_STREAM_DATA) {
        return XLINK_CORRUPT;
    }
    if (expire(s, now_us) || s->phase == XLINK_STREAM_STOPPED) {
        return XLINK_DENIED;
    }
    if (code == XLINK_CANONICAL_STREAM_ABORT && !offset && !limit &&
        s->phase != XLINK_STREAM_FINISHED) {
        fail(s, XLINK_CANCELLED, now_us, false);
        if (s->idle_at == 0) {
            s->history_through = 0;
        }
        return XLINK_OK;
    }
    if (s->config->receive) {
        switch (code) {
            case XLINK_CANONICAL_STREAM_OPEN:
                return accept_open(s, offset, limit, now_us);
            case XLINK_CANONICAL_STREAM_DATA:
                return limit ? XLINK_DENIED
                             : write_block(s, offset, r->payload,
                                           r->payload_size, now_us);
            case XLINK_CANONICAL_STREAM_PROBE:
                if (!offset && !limit && s->phase == XLINK_STREAM_ACTIVE) {
                    return feedback(s, XLINK_CANONICAL_STREAM_ACK, s->next,
                                    s->limit, now_us);
                }
                break;
            case XLINK_CANONICAL_STREAM_FIN:
                return limit ? XLINK_DENIED : accept_fin(s, offset, now_us);
        }
    } else if (code == XLINK_CANONICAL_STREAM_ACK &&
               s->phase != XLINK_STREAM_FINISHED) {
        return ack(s, offset, limit, now_us);
    } else if (code == XLINK_CANONICAL_STREAM_FIN_ACK && !limit &&
               offset == s->config->total &&
               s->phase == XLINK_STREAM_FINISHING && s->attempts) {
        terminal(s, XLINK_STREAM_FINISHED, XLINK_OK, now_us);
        return XLINK_OK;
    }
    return XLINK_DENIED;
}

xlink_status_t xlink_stream_step(xlink_stream_t* s, uint64_t now_us) {
    xlink_status_t status = ready(s);
    if (status != XLINK_OK) {
        return status;
    }
    if (expire(s, now_us)) {
        return XLINK_TIMEOUT;
    }
    bool active = running(s);
    if (!active && now_us > s->history_through) {
        s->queued = false;
    }
    if (!s->queued || now_us < s->due_at) {
        return XLINK_NOT_FOUND;
    }
    const xlink_stream_config_t* c = s->config;
    bool repeat = active && !c->receive;
    bool data = s->code == XLINK_CANONICAL_STREAM_DATA;
    const xlink_canonical_record_t record = {
        .source_generation = c->local.generation,
        .target_generation = c->remote.generation,
        .identity.stream = {.message_id = s->send_id,
                            .stream_id = c->stream_id,
                            .offset = s->advertised_next,
                            .limit = s->advertised_limit},
        .payload = data ? c->buffer : NULL,
        .payload_size = data ? s->block_size : 0U,
        .domain = c->domain,
        .source = c->local.node,
        .destination = c->remote.node,
        .source_endpoint = c->local.endpoint,
        .destination_endpoint = c->remote.endpoint,
        .kind = XLINK_CANONICAL_STREAM,
        .traffic_class = c->traffic_class,
        .code = s->code,
    };
    uint64_t deadline = active ? s->idle_at : after(s->history_through, 1U);
    uint64_t residence = after(now_us, c->residence_us);
    if (residence < deadline) {
        deadline = residence;
    }
    if (now_us >= deadline) {
        s->queued = false;
        return XLINK_TIMEOUT;
    }
    s->in_callback = true;
    status = c->send(c->send_context, &record, deadline);
    s->in_callback = false;
    s->due_at = after(now_us, c->retry_us);
    if (status == XLINK_OK) {
        if (repeat) {
            ++s->attempts;
        } else {
            s->queued = false;
        }
    } else if (status != XLINK_BUSY) {
        if (active) {
            fail(s, status, now_us, false);
        } else {
            s->queued = false;
        }
    }
    return status;
}

bool xlink_stream_next(const xlink_stream_t* s, uint64_t now_us,
                       uint64_t* wake_us) {
    if (!s || !s->config || !wake_us) {
        return false;
    }
    bool active = running(s);
    bool pending = s->queued && (active || now_us <= s->history_through);
    if (!active && !pending) {
        return false;
    }
    uint64_t next = active ? expires(s) : after(s->history_through, 1U);
    if (pending && s->due_at < next) {
        next = s->due_at;
    }
    *wake_us = next > now_us ? next : now_us;
    return true;
}

xlink_status_t xlink_stream_progress(const xlink_stream_t* s,
                                     xlink_stream_progress_t* out) {
    if (!s || !s->config || !out) {
        return XLINK_INVALID;
    }
    bool completed =
        s->phase == XLINK_STREAM_STOPPED || s->phase == XLINK_STREAM_FINISHED;
    *out = (xlink_stream_progress_t){.next = s->next,
                                     .limit = s->limit,
                                     .phase = (xlink_stream_phase_t)s->phase,
                                     .outcome =
                                         completed ? s->outcome : XLINK_BUSY};
    return XLINK_OK;
}

xlink_status_t xlink_stream_deinit(xlink_stream_t* s, uint64_t now_us) {
    xlink_status_t status = ready(s);
    if (status != XLINK_OK) {
        return status;
    }
    if (running(s) || (s->history_through && now_us <= s->history_through)) {
        return XLINK_BUSY;
    }
    *s = (xlink_stream_t){0};
    return XLINK_OK;
}
