/**
 * \file            runtime.c
 * \brief           Assemble bounded protocol components under one executor
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/xlink.h>

static uint64_t read_clock(const xlink_config_t* c) {
    if (c->now) {
        return c->now(c->clock_context);
    }
    return c->kernel->now ? c->kernel->now(c->kernel->clock_context) : 0;
}

static uint64_t generation(const xlink_config_t* c, uint16_t node) {
    unsigned locals = (unsigned)c->kernel->node_count - c->kernel->peer_count;
    for (unsigned i = 0; i < locals; ++i) {
        if (c->kernel->nodes[i].id == node) {
            return c->node_generations[i];
        }
    }
    return 0;
}

static const xlink_delivery_config_t* delivery_config(const xlink_config_t* c,
                                                      uint16_t node) {
    for (unsigned i = 0; i < c->delivery_count; ++i) {
        if (c->deliveries[i].config->node == node) {
            return c->deliveries[i].config;
        }
    }
    return NULL;
}

static bool sample_id(const xlink_config_t* c, uint32_t id) {
    for (unsigned i = 0; i < c->kernel->flow_count; ++i) {
        if (c->kernel->flows[i].id == id) {
            return true;
        }
    }
    return false;
}

static xlink_status_t check_deliveries(const xlink_config_t* c) {
    for (unsigned i = 0; i < c->delivery_count; ++i) {
        const xlink_runtime_delivery_t* engine = &c->deliveries[i];
        const xlink_delivery_config_t* d = engine->config;
        if (!engine->state || !d || !d->generation ||
            d->domain != c->kernel->domain ||
            d->generation != generation(c, d->node)) {
            return XLINK_INVALID;
        }
        if (engine->state->config) {
            return XLINK_BUSY;
        }
        for (unsigned j = 0; j < i; ++j) {
            const xlink_runtime_delivery_t* prior = &c->deliveries[j];
            if (prior->state == engine->state ||
                prior->config->node == d->node ||
                prior->config->identity == d->identity) {
                return XLINK_DUPLICATE;
            }
        }
    }
    for (unsigned i = 0; i < c->reliable_count; ++i) {
        const xlink_runtime_reliable_t* r = &c->reliable[i];
        if (!r->id || r->delivery >= c->delivery_count) {
            return XLINK_INVALID;
        }
        const xlink_delivery_config_t* engine =
            c->deliveries[r->delivery].config;
        if (!engine->bindings || r->binding >= engine->binding_count ||
            engine->bindings[r->binding].incoming) {
            return XLINK_INVALID;
        }
        if (sample_id(c, r->id)) {
            return XLINK_DUPLICATE;
        }
        for (unsigned j = 0; j < i; ++j) {
            const xlink_runtime_reliable_t* prior = &c->reliable[j];
            if (prior->id == r->id || (prior->delivery == r->delivery &&
                                       prior->binding == r->binding)) {
                return XLINK_DUPLICATE;
            }
        }
    }
    return XLINK_OK;
}

static bool same_stream(const xlink_stream_config_t* a,
                        const xlink_stream_config_t* b) {
    return a->local.node == b->local.node &&
           a->local.endpoint == b->local.endpoint &&
           a->remote.node == b->remote.node &&
           a->remote.endpoint == b->remote.endpoint &&
           a->stream_id == b->stream_id;
}

static xlink_status_t check_streams(const xlink_config_t* c) {
    for (unsigned i = 0; i < c->stream_count; ++i) {
        const xlink_runtime_stream_t* stream = &c->streams[i];
        const xlink_stream_config_t* s = stream->config;
        if (!stream->state || !stream->id || !s || !s->local.generation ||
            s->local.generation != generation(c, s->local.node) ||
            s->domain != c->kernel->domain) {
            return XLINK_INVALID;
        }
        if (stream->state->config) {
            return XLINK_BUSY;
        }
        if (sample_id(c, stream->id)) {
            return XLINK_DUPLICATE;
        }
        for (unsigned j = 0; j < c->reliable_count; ++j) {
            if (c->reliable[j].id == stream->id) {
                return XLINK_DUPLICATE;
            }
        }
        const xlink_delivery_config_t* d = delivery_config(c, s->local.node);
        if (d && d->identity != s->identity) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < c->delivery_count; ++j) {
            d = c->deliveries[j].config;
            if (d->identity == s->identity && d->node != s->local.node) {
                return XLINK_INVALID;
            }
        }
        for (unsigned j = 0; j < i; ++j) {
            const xlink_runtime_stream_t* prior = &c->streams[j];
            if (prior->id == stream->id || prior->state == stream->state ||
                same_stream(prior->config, s)) {
                return XLINK_DUPLICATE;
            }
            bool same_node = prior->config->local.node == s->local.node;
            if ((prior->config->identity == s->identity) != same_node) {
                return XLINK_INVALID;
            }
        }
    }
    return XLINK_OK;
}

static xlink_status_t check_config(const xlink_config_t* c) {
    if (!c || !c->kernel || !c->kernel->nodes ||
        c->kernel->node_count <= c->kernel->peer_count ||
        !c->node_generations ||
        (c->kernel->flow_count &&
         (!c->kernel->flows || !c->sample_sequences)) ||
        (c->delivery_count && !c->deliveries) ||
        (c->reliable_count && !c->reliable) ||
        (c->stream_count && !c->streams) ||
        ((c->delivery_count || c->stream_count) && !c->now &&
         !c->kernel->now) ||
        (c->now && c->kernel->now &&
         (c->now != c->kernel->now ||
          c->clock_context != c->kernel->clock_context))) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < c->kernel->node_count; ++i) {
        if (!c->node_generations[i]) {
            return XLINK_INVALID;
        }
    }
    for (unsigned i = 0; i < c->kernel->flow_count; ++i) {
        if (c->kernel->flows[i].timed && !c->now && !c->kernel->now) {
            return XLINK_INVALID;
        }
    }
    xlink_status_t status = check_deliveries(c);
    return status == XLINK_OK ? check_streams(c) : status;
}

xlink_status_t xlink_init(xlink_t* r, const xlink_config_t* c) {
    if (!r) {
        return XLINK_INVALID;
    }
    if (r->config || r->calling) {
        return XLINK_BUSY;
    }
    xlink_status_t status = check_config(c);
    if (status != XLINK_OK) {
        return status;
    }

    r->calling = true;
    uint64_t now = read_clock(c);
    unsigned deliveries = 0, streams = 0;
    /* Newly opened reliable components have no operations to drain. Starting
     * them before the kernel keeps its node bindings untouched on rejection. */
    while (deliveries < c->delivery_count) {
        const xlink_runtime_delivery_t* e = &c->deliveries[deliveries];
        status = xlink_delivery_init(e->state, e->config, now);
        if (status != XLINK_OK) {
            break;
        }
        ++deliveries;
    }
    while (status == XLINK_OK && streams < c->stream_count) {
        const xlink_runtime_stream_t* s = &c->streams[streams];
        status = xlink_stream_init(s->state, s->config);
        if (status == XLINK_OK) {
            ++streams;
        }
    }
    if (status == XLINK_OK) {
        status = xlink_kernel_init(&r->kernel, c->kernel);
    }
    if (status != XLINK_OK) {
        while (streams) {
            (void)xlink_stream_deinit(c->streams[--streams].state, now);
        }
        while (deliveries) {
            (void)xlink_delivery_close(c->deliveries[--deliveries].state, now);
        }
        r->calling = false;
        return status;
    }
    /* Kernel init validated unique nodes and made all of them UNBOUND at
     * generation zero. Their new nonzero generations were checked above. */
    for (unsigned i = 0; i < c->kernel->node_count; ++i) {
        (void)xlink_kernel_bind(&r->kernel, c->kernel->nodes[i].id,
                                c->node_generations[i]);
    }
    for (unsigned i = 0; i < c->kernel->flow_count; ++i) {
        c->sample_sequences[i] = 0;
    }
    r->config = c;
    r->now_us = now;
    r->cursor = 0;
    r->calling = false;
    r->quiesced = false;
    r->closing = false;
    return XLINK_OK;
}

static xlink_status_t refresh_clock(xlink_t* r) {
    uint64_t now = read_clock(r->config);
    if (now < r->now_us) {
        return XLINK_INVALID;
    }
    r->now_us = now;
    return XLINK_OK;
}

static xlink_status_t leave(xlink_t* r, xlink_status_t status) {
    r->calling = false;
    return status;
}

static xlink_status_t enter(xlink_t* r, bool during_close, bool timed) {
    if (!r) {
        return XLINK_INVALID;
    }
    if (r->calling || (!during_close && r->quiesced)) {
        return XLINK_BUSY;
    }
    if (!r->config) {
        return XLINK_INVALID;
    }
    r->calling = true;
    xlink_status_t status = timed ? refresh_clock(r) : XLINK_OK;
    return status == XLINK_OK ? status : leave(r, status);
}

static xlink_status_t send_sample(xlink_t* r,
                                  const xlink_kernel_binding_t* binding,
                                  const xlink_kernel_message_t* sample) {
    const xlink_kernel_flow_t* f = binding->flow;
    if (!r->config->send_sample) {
        return XLINK_UNSUPPORTED;
    }
    uint64_t expires = sample->expires_us ? *sample->expires_us : UINT64_MAX;
    if (r->now_us >= expires) {
        return XLINK_TIMEOUT;
    }
    const xlink_canonical_record_t record = {
        .source_generation = sample->source_generation,
        .target_generation = sample->target_generation,
        .identity.sequence = sample->sequence,
        .payload = sample->data,
        .payload_size = sample->size,
        .domain = binding->domain,
        .source = f->source,
        .destination = f->destination,
        .source_endpoint = f->source_endpoint,
        .destination_endpoint = f->destination_endpoint,
        .kind = XLINK_CANONICAL_SAMPLE,
        .traffic_class = f->traffic_class,
    };
    return r->config->send_sample(r->config->send_context, &record, expires);
}

static xlink_status_t publish(xlink_t* r, uint32_t id, const uint8_t* payload,
                              uint16_t size, const uint64_t* expires) {
    xlink_status_t status = enter(r, false, true);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_kernel_binding_t binding;
    status = xlink_kernel_describe(&r->kernel, id, &binding);
    if (status != XLINK_OK) {
        return leave(r, status);
    }
    const xlink_kernel_flow_t* f = binding.flow;
    if (f->kind != XLINK_KERNEL_SAMPLE) {
        return leave(r, XLINK_UNSUPPORTED);
    }
    if (binding.source_peer) {
        return leave(r, XLINK_DENIED);
    }
    if (f->size != size || (size && !payload) ||
        f->timed != (expires != NULL)) {
        return leave(r, XLINK_INVALID);
    }
    uint32_t* seq = &r->config->sample_sequences[f - r->config->kernel->flows];
    const xlink_kernel_message_t sample = {
        .source_generation = binding.source_generation,
        .target_generation = binding.target_generation,
        .sequence = *seq,
        .expires_us = expires,
        .data = payload,
        .size = size,
    };
    status = binding.target_peer ? send_sample(r, &binding, &sample)
                                 : xlink_kernel_submit(&r->kernel, id, &sample);
    if (status == XLINK_OK) {
        ++*seq;
    }
    return leave(r, status);
}

xlink_status_t xlink_publish(xlink_t* r, uint32_t id, const uint8_t* payload,
                             uint16_t size) {
    return publish(r, id, payload, size, NULL);
}

xlink_status_t xlink_publish_until(xlink_t* r, uint32_t id,
                                   const uint8_t* payload, uint16_t size,
                                   uint64_t expires) {
    return publish(r, id, payload, size, &expires);
}

static xlink_status_t reliable_send(xlink_t* r, uint8_t kind, uint32_t id,
                                    const uint8_t* payload, uint16_t size,
                                    uint64_t deadline,
                                    xlink_delivery_token_t* token) {
    xlink_status_t status = enter(r, false, true);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_config_t* c = r->config;
    for (unsigned i = 0; i < c->reliable_count; ++i) {
        const xlink_runtime_reliable_t* flow = &c->reliable[i];
        if (flow->id == id) {
            const xlink_runtime_delivery_t* d = &c->deliveries[flow->delivery];
            status =
                d->config->bindings[flow->binding].kind == kind
                    ? xlink_delivery_submit(d->state, flow->binding, payload,
                                            size, deadline, r->now_us, token)
                    : XLINK_UNSUPPORTED;
            return leave(r, status);
        }
    }
    return leave(r, XLINK_NOT_FOUND);
}

xlink_status_t xlink_event_send(xlink_t* r, uint32_t id, const uint8_t* payload,
                                uint16_t size, uint64_t deadline,
                                xlink_delivery_token_t* token) {
    return reliable_send(r, XLINK_CANONICAL_EVENT, id, payload, size, deadline,
                         token);
}

xlink_status_t xlink_rpc_call(xlink_t* r, uint32_t id, const uint8_t* payload,
                              uint16_t size, uint64_t deadline,
                              xlink_delivery_token_t* token) {
    return reliable_send(r, XLINK_CANONICAL_REQUEST, id, payload, size,
                         deadline, token);
}

static xlink_delivery_t* find_delivery(const xlink_config_t* c, uint16_t node) {
    for (unsigned i = 0; i < c->delivery_count; ++i) {
        const xlink_runtime_delivery_t* engine = &c->deliveries[i];
        if (engine->config->node == node && engine->state->config) {
            return engine->state;
        }
    }
    return NULL;
}

xlink_status_t xlink_rpc_reply(xlink_t* r, uint16_t node,
                               xlink_delivery_token_t request, uint8_t outcome,
                               const uint8_t* payload, uint16_t size) {
    xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_delivery_t* d = find_delivery(r->config, node);
    return leave(r, d ? xlink_delivery_resolve(d, request, outcome, payload,
                                               size, r->now_us)
                      : XLINK_NOT_FOUND);
}

xlink_status_t xlink_cancel(xlink_t* r, uint16_t node,
                            xlink_delivery_token_t operation) {
    xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_delivery_t* d = find_delivery(r->config, node);
    return leave(r, d ? xlink_delivery_cancel(d, operation, r->now_us)
                      : XLINK_NOT_FOUND);
}

static xlink_status_t stream_enter(xlink_t* r, uint32_t id, bool during_close,
                                   xlink_stream_t** out) {
    xlink_status_t status = enter(r, during_close, true);
    if (status != XLINK_OK) {
        return status;
    }
    for (unsigned i = 0; i < r->config->stream_count; ++i) {
        const xlink_runtime_stream_t* s = &r->config->streams[i];
        if (s->id == id && s->state->config) {
            *out = s->state;
            return XLINK_OK;
        }
    }
    return leave(r, XLINK_NOT_FOUND);
}

static xlink_status_t stream_op(xlink_t* r, uint32_t id, bool during_close,
                                xlink_status_t (*action)(xlink_stream_t*,
                                                         uint64_t)) {
    xlink_stream_t* s;
    xlink_status_t status = stream_enter(r, id, during_close, &s);
    return status == XLINK_OK ? leave(r, action(s, r->now_us)) : status;
}

xlink_status_t xlink_runtime_stream_open(xlink_t* r, uint32_t id) {
    return stream_op(r, id, false, xlink_stream_open);
}

xlink_status_t xlink_runtime_stream_write(xlink_t* r, uint32_t id,
                                          const uint8_t* payload,
                                          uint16_t size) {
    xlink_stream_t* s;
    xlink_status_t status = stream_enter(r, id, false, &s);
    return status == XLINK_OK
               ? leave(r, xlink_stream_write(s, payload, size, r->now_us))
               : status;
}

xlink_status_t xlink_runtime_stream_grant(xlink_t* r, uint32_t id,
                                          uint32_t limit) {
    xlink_stream_t* s;
    xlink_status_t status = stream_enter(r, id, false, &s);
    return status == XLINK_OK
               ? leave(r, xlink_stream_grant(s, limit, r->now_us))
               : status;
}

xlink_status_t xlink_runtime_stream_finish(xlink_t* r, uint32_t id) {
    return stream_op(r, id, false, xlink_stream_finish);
}

xlink_status_t xlink_runtime_stream_cancel(xlink_t* r, uint32_t id) {
    return stream_op(r, id, true, xlink_stream_cancel);
}

xlink_status_t xlink_runtime_stream_progress(xlink_t* r, uint32_t id,
                                             xlink_stream_progress_t* out) {
    xlink_stream_t* s;
    xlink_status_t status = stream_enter(r, id, true, &s);
    return status == XLINK_OK ? leave(r, xlink_stream_progress(s, out))
                              : status;
}

static xlink_status_t sample_ingress(xlink_t* r,
                                     const xlink_canonical_record_t* record,
                                     uint64_t first, const uint64_t* expires) {
    const xlink_kernel_config_t* k = r->config->kernel;
    const xlink_kernel_flow_t* found = NULL;
    for (unsigned i = 0; i < k->flow_count; ++i) {
        const xlink_kernel_flow_t* f = &k->flows[i];
        if (f->kind == XLINK_KERNEL_SAMPLE && f->source == record->source &&
            f->source_endpoint == record->source_endpoint &&
            f->destination == record->destination &&
            f->destination_endpoint == record->destination_endpoint &&
            f->traffic_class == record->traffic_class) {
            if (found) {
                return XLINK_DUPLICATE;
            }
            found = f;
        }
    }
    if (!found) {
        return XLINK_DENIED;
    }
    const xlink_kernel_message_t sample = {
        .source_generation = record->source_generation,
        .target_generation = record->target_generation,
        .sequence = record->identity.sequence,
        .expires_us = expires,
        .data = record->payload,
        .size = record->payload_size,
    };
    return xlink_kernel_ingress(&r->kernel, found->id, &sample, first);
}

static xlink_status_t stream_ingress(xlink_t* r,
                                     const xlink_canonical_record_t* record) {
    for (unsigned i = 0; i < r->config->stream_count; ++i) {
        const xlink_runtime_stream_t* s = &r->config->streams[i];
        const xlink_stream_config_t* c = s->config;
        if (c->local.node == record->destination &&
            c->local.endpoint == record->destination_endpoint &&
            c->remote.node == record->source &&
            c->remote.endpoint == record->source_endpoint &&
            c->stream_id == record->identity.stream.stream_id) {
            return xlink_stream_accept(s->state, record, r->now_us);
        }
    }
    return XLINK_DENIED;
}

xlink_status_t xlink_ingress(xlink_t* r, const xlink_canonical_record_t* record,
                             uint64_t first, const uint64_t* expires) {
    xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    if (r->closing) {
        return leave(r, XLINK_BUSY);
    }
    if (!record || (record->payload_size && !record->payload) ||
        (record->kind != XLINK_CANONICAL_SAMPLE && expires)) {
        return leave(r, XLINK_INVALID);
    }
    if (record->domain != r->config->kernel->domain ||
        (expires && first > r->now_us)) {
        return leave(r, XLINK_DENIED);
    }
    if (r->quiesced && record->kind != XLINK_CANONICAL_ACK &&
        record->kind != XLINK_CANONICAL_RESPONSE &&
        !(record->kind == XLINK_CANONICAL_STREAM &&
          record->code != XLINK_CANONICAL_STREAM_OPEN)) {
        return leave(r, XLINK_DENIED);
    }
    switch (record->kind) {
        case XLINK_CANONICAL_SAMPLE:
            status = sample_ingress(r, record, first, expires);
            break;
        case XLINK_CANONICAL_STREAM:
            status = stream_ingress(r, record);
            break;
        case XLINK_CANONICAL_EVENT:
        case XLINK_CANONICAL_REQUEST:
        case XLINK_CANONICAL_RESPONSE:
        case XLINK_CANONICAL_ACK: {
            xlink_delivery_t* d = find_delivery(r->config, record->destination);
            status =
                d ? xlink_delivery_ingress(d, record, r->now_us) : XLINK_DENIED;
            break;
        }
        default:
            status = XLINK_UNSUPPORTED;
            break;
    }
    return leave(r, status);
}

static xlink_status_t work_one(xlink_t* r, uint16_t i, size_t* work) {
    if (i == 0) {
        return r->kernel.config ? xlink_kernel_step(&r->kernel, 1, work)
                                : XLINK_OK;
    }
    --i;
    const xlink_config_t* c = r->config;
    if (i < c->delivery_count) {
        xlink_delivery_t* d = c->deliveries[i].state;
        return d->config && !r->closing
                   ? xlink_delivery_step(d, r->now_us, 1, work)
                   : XLINK_OK;
    }
    xlink_stream_t* s = c->streams[i - c->delivery_count].state;
    uint64_t wake;
    if (xlink_stream_next(s, r->now_us, &wake) && wake <= r->now_us) {
        (void)xlink_stream_step(s, r->now_us);
        *work = 1;
    }
    return XLINK_OK;
}

xlink_status_t xlink_step(xlink_t* r, size_t budget, size_t* worked) {
    if (!worked) {
        return XLINK_INVALID;
    }
    *worked = 0;
    xlink_status_t status = enter(r, true, false);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_config_t* c = r->config;
    const uint16_t count =
        (uint16_t)(1U + (unsigned)c->delivery_count + c->stream_count);
    uint16_t idle = 0;
    while (*worked < budget && idle < count) {
        status = refresh_clock(r);
        if (status != XLINK_OK) {
            break;
        }
        size_t work = 0;
        status = work_one(r, r->cursor, &work);
        if (++r->cursor == count) {
            r->cursor = 0;
        }
        *worked += work;
        if (status != XLINK_OK) {
            break;
        }
        idle = work ? 0 : (uint16_t)(idle + 1U);
    }
    return leave(r, status);
}

static bool stream_eligible(const xlink_stream_t* s, bool closing, uint64_t now,
                            uint64_t* candidate) {
    if (xlink_stream_next(s, now, candidate)) {
        return true;
    }
    /* A terminal Stream can owe history after the last pending send. */
    if (closing && s->history_through && s->history_through >= now &&
        s->history_through < UINT64_MAX) {
        *candidate = s->history_through + 1U;
        return true;
    }
    return false;
}

bool xlink_runtime_service_next(const xlink_t* r,
                                xlink_runtime_service_t service, uint8_t index,
                                uint64_t now, uint64_t* ready,
                                uint64_t* deadline) {
    if (!r || !r->config || r->calling || now < r->now_us || !ready ||
        !deadline || ready == deadline) {
        return false;
    }
    const xlink_config_t* c = r->config;
    uint64_t candidate = now;
    uint64_t expiry = UINT64_MAX;
    bool found;
    switch (service) {
        case XLINK_RUNTIME_FLOW:
            found = xlink_kernel_flow_ready(&r->kernel, index, &expiry);
            break;
        case XLINK_RUNTIME_DELIVERY:
            found = !r->closing && index < c->delivery_count &&
                    xlink_delivery_next(c->deliveries[index].state, now,
                                        &candidate) == XLINK_OK;
            break;
        case XLINK_RUNTIME_STREAM:
            found = index < c->stream_count &&
                    stream_eligible(c->streams[index].state, r->closing, now,
                                    &candidate);
            break;
        default:
            return false;
    }
    if (found) {
        *ready = candidate;
        *deadline = expiry;
    }
    return found;
}

xlink_status_t xlink_runtime_service_step(xlink_t* r,
                                          xlink_runtime_service_t service,
                                          uint8_t index) {
    const xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_config_t* c = r->config;
    uint16_t position;
    switch (service) {
        case XLINK_RUNTIME_FLOW:
            return leave(r, r->kernel.config
                                ? xlink_kernel_step_flow(&r->kernel, index)
                                : XLINK_NOT_FOUND);
        case XLINK_RUNTIME_DELIVERY:
            if (index >= c->delivery_count) {
                return leave(r, XLINK_INVALID);
            }
            position = (uint16_t)(1U + index);
            break;
        case XLINK_RUNTIME_STREAM:
            if (index >= c->stream_count) {
                return leave(r, XLINK_INVALID);
            }
            position = (uint16_t)(1U + c->delivery_count + index);
            break;
        default:
            return leave(r, XLINK_INVALID);
    }
    size_t worked = 0;
    const xlink_status_t outcome = work_one(r, position, &worked);
    return leave(r, outcome == XLINK_OK && !worked ? XLINK_NOT_FOUND : outcome);
}

xlink_status_t xlink_next_deadline(xlink_t* r, uint64_t* wake) {
    if (!wake) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t earliest = UINT64_MAX;
    bool found = xlink_kernel_ready(&r->kernel);
    if (found) {
        earliest = r->now_us;
    }
    const xlink_config_t* c = r->config;
    for (unsigned i = 0; !r->closing && i < c->delivery_count; ++i) {
        uint64_t candidate;
        if (xlink_delivery_next(c->deliveries[i].state, r->now_us,
                                &candidate) == XLINK_OK &&
            (!found || candidate < earliest)) {
            earliest = candidate;
            found = true;
        }
    }
    for (unsigned i = 0; i < c->stream_count; ++i) {
        uint64_t candidate;
        const xlink_stream_t* s = c->streams[i].state;
        const bool reported =
            stream_eligible(s, r->closing, r->now_us, &candidate);
        if (reported && (!found || candidate < earliest)) {
            earliest = candidate;
            found = true;
        }
    }
    if (found) {
        *wake = earliest;
    }
    return leave(r, found ? XLINK_OK : XLINK_NOT_FOUND);
}

static xlink_status_t close_kernel(xlink_t* r) {
    if (!r->kernel.config) {
        return XLINK_OK;
    }
    const xlink_config_t* c = r->config;
    const xlink_kernel_config_t* k = c->kernel;
    for (unsigned i = 0; i < k->node_count; ++i) {
        xlink_status_t status = xlink_kernel_quiesce(&r->kernel, k->nodes[i].id,
                                                     c->node_generations[i]);
        if (status != XLINK_OK) {
            return status;
        }
    }
    size_t ignored;
    xlink_status_t status = xlink_kernel_step(
        &r->kernel, (size_t)k->node_count + k->flow_count, &ignored);
    if (status != XLINK_OK) {
        return status;
    }
    for (unsigned i = 0; i < k->node_count; ++i) {
        status = xlink_kernel_unbind(&r->kernel, k->nodes[i].id,
                                     c->node_generations[i]);
        if (status != XLINK_OK) {
            return status;
        }
    }
    return xlink_kernel_deinit(&r->kernel);
}

static xlink_status_t close_stream(xlink_stream_t* s, uint64_t now) {
    if (!s->config) {
        return XLINK_OK;
    }
    xlink_status_t status = xlink_stream_deinit(s, now);
    if (status == XLINK_BUSY) {
        xlink_stream_progress_t progress;
        if (xlink_stream_progress(s, &progress) == XLINK_OK &&
            (progress.phase == XLINK_STREAM_OPENING ||
             progress.phase == XLINK_STREAM_ACTIVE ||
             progress.phase == XLINK_STREAM_FINISHING)) {
            (void)xlink_stream_cancel(s, now);
        }
    }
    return status;
}

xlink_status_t xlink_runtime_quiesce(xlink_t* r) {
    const xlink_status_t status = enter(r, true, false);
    if (status != XLINK_OK) {
        return status;
    }
    r->quiesced = true;
    return leave(r, XLINK_OK);
}

static xlink_status_t drain_runtime(xlink_t* r) {
    r->closing = true;
    const xlink_config_t* c = r->config;
    xlink_status_t status = close_kernel(r);
    if (status != XLINK_OK) {
        return status;
    }
    bool busy = false;
    for (unsigned i = 0; i < c->delivery_count; ++i) {
        xlink_delivery_t* d = c->deliveries[i].state;
        if (!d->config) {
            continue;
        }
        status = xlink_delivery_close(d, r->now_us);
        if (status != XLINK_OK && status != XLINK_BUSY) {
            return status;
        }
        busy |= status == XLINK_BUSY;
    }
    for (unsigned i = 0; i < c->stream_count; ++i) {
        status = close_stream(c->streams[i].state, r->now_us);
        if (status != XLINK_OK && status != XLINK_BUSY) {
            return status;
        }
        busy |= status == XLINK_BUSY;
    }
    return busy ? XLINK_BUSY : XLINK_OK;
}

xlink_status_t xlink_runtime_drain(xlink_t* r) {
    const xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    return leave(r, r->quiesced ? drain_runtime(r) : XLINK_DENIED);
}

xlink_status_t xlink_deinit(xlink_t* r) {
    xlink_status_t status = enter(r, true, true);
    if (status != XLINK_OK) {
        return status;
    }
    r->quiesced = true;
    status = drain_runtime(r);
    if (status != XLINK_OK) {
        return leave(r, status);
    }
    *r = (xlink_t){0};
    return XLINK_OK;
}
