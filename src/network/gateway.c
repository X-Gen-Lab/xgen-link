/**
 * \file            gateway.c
 * \brief           Authorize, correlate and settle cross-domain RPC requests
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/network/gateway.h>

#include <string.h>

enum { SLOT_FREE, SLOT_WAITING, SLOT_READY };

static bool address_valid(xlink_gateway_address_t address) {
    return address.domain && address.node && address.endpoint;
}

static bool same_address(xlink_gateway_address_t a, xlink_gateway_address_t b) {
    return a.domain == b.domain && a.node == b.node && a.endpoint == b.endpoint;
}

xlink_status_t xlink_gateway_check_edges(const xlink_gateway_edge_t* edges,
                                         uint8_t count) {
    if (!edges || !count) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0; i < count; ++i) {
        const xlink_gateway_edge_t* edge = &edges[i];
        if (!address_valid(edge->upstream) ||
            !address_valid(edge->downstream) ||
            edge->upstream.domain == edge->downstream.domain || !edge->rank) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < count; ++j) {
            if (same_address(edge->upstream, edges[j].upstream) &&
                edge->rank != edges[j].rank) {
                return XLINK_INVALID;
            }
            if (same_address(edge->downstream, edges[j].upstream) &&
                edge->rank <= edges[j].rank) {
                return XLINK_DENIED;
            }
        }
    }
    return XLINK_OK;
}

typedef struct {
    uintptr_t start;
    size_t size;
} area_t;

static bool overlaps(area_t a, area_t b) {
    return a.size && b.size &&
           (a.start <= b.start ? b.start - a.start < a.size
                               : a.start - b.start < b.size);
}

static bool disjoint(const xlink_gateway_t* gateway,
                     const xlink_gateway_config_t* c) {
    const area_t fixed[] = {
        {(uintptr_t)gateway, sizeof(*gateway)},
        {(uintptr_t)c, sizeof(*c)},
        {(uintptr_t)c->edges, c->edge_count * sizeof(*c->edges)},
        {(uintptr_t)c->rules, c->rule_count * sizeof(*c->rules)},
        {(uintptr_t)c->slots, c->slot_count * sizeof(*c->slots)}};
    for (unsigned i = 0; i < sizeof(fixed) / sizeof(fixed[0]); ++i) {
        for (unsigned j = 0; j < i; ++j) {
            if (overlaps(fixed[i], fixed[j])) {
                return false;
            }
        }
    }
    for (unsigned i = 0; i < c->slot_count; ++i) {
        const xlink_gateway_slot_t* slot = &c->slots[i];
        area_t bytes = {(uintptr_t)slot->response, slot->response_capacity};
        if (bytes.size &&
            (!bytes.start || bytes.size - 1U > UINTPTR_MAX - bytes.start)) {
            return false;
        }
        for (unsigned j = 0; j < sizeof(fixed) / sizeof(fixed[0]); ++j) {
            if (overlaps(bytes, fixed[j])) {
                return false;
            }
        }
        for (unsigned j = 0; j < i; ++j) {
            area_t previous = {(uintptr_t)c->slots[j].response,
                               c->slots[j].response_capacity};
            if (overlaps(bytes, previous)) {
                return false;
            }
        }
    }
    return true;
}

static xlink_status_t check_rule(const xlink_gateway_t* gateway,
                                 const xlink_gateway_config_t* c,
                                 const xlink_gateway_rule_t* rule) {
    if (rule->gateway != gateway || !rule->upstream || !rule->downstream ||
        rule->upstream == rule->downstream || !rule->admit ||
        !rule->max_downstream_us || !rule->upstream_reply_us ||
        rule->edge >= c->edge_count) {
        return XLINK_INVALID;
    }
    /* Match the installed tables, so an incorrectly assembled binding index
     * cannot redirect a side effect to a different endpoint. */
    const xlink_delivery_config_t* up = rule->upstream->config;
    const xlink_delivery_config_t* down = rule->downstream->config;
    if (!up || !down || up->identity == down->identity ||
        rule->upstream_binding >= up->binding_count ||
        rule->downstream_binding >= down->binding_count ||
        rule->upstream_reply_us < up->residence_us) {
        return XLINK_INVALID;
    }
    const xlink_delivery_binding_t* in = &up->bindings[rule->upstream_binding];
    const xlink_delivery_binding_t* out =
        &down->bindings[rule->downstream_binding];
    const xlink_gateway_edge_t* edge = &c->edges[rule->edge];
    xlink_gateway_address_t local = {up->domain, up->node, in->local_endpoint};
    xlink_gateway_address_t target = {down->domain, down->peers[out->peer].node,
                                      out->peer_endpoint};
    if (!in->incoming || out->incoming || in->kind != XLINK_CANONICAL_REQUEST ||
        out->kind != XLINK_CANONICAL_REQUEST || in->context != rule ||
        out->context != rule || in->receive != xlink_gateway_receive ||
        out->complete != xlink_gateway_complete ||
        !same_address(local, edge->upstream) ||
        !same_address(target, edge->downstream)) {
        return XLINK_DENIED;
    }
    if (in->max_request > out->max_request ||
        out->max_response > in->max_response) {
        return XLINK_NO_SPACE;
    }
    for (unsigned i = 0; i < c->slot_count; ++i) {
        if (c->slots[i].response_capacity >= out->max_response) {
            return XLINK_OK;
        }
    }
    return XLINK_NO_SPACE;
}

xlink_status_t xlink_gateway_init(xlink_gateway_t* gateway,
                                  const xlink_gateway_config_t* c) {
    if (!gateway || !c || !c->rules || !c->rule_count || !c->slots ||
        !c->slot_count || !c->now || !c->edges || !c->edge_count) {
        return XLINK_INVALID;
    }
    if (gateway->config) {
        return XLINK_BUSY;
    }
    if (!disjoint(gateway, c)) {
        return XLINK_INVALID;
    }
    xlink_status_t status = xlink_gateway_check_edges(c->edges, c->edge_count);
    if (status != XLINK_OK) {
        return status;
    }
    for (unsigned i = 0; i < c->rule_count; ++i) {
        status = check_rule(gateway, c, &c->rules[i]);
        if (status != XLINK_OK) {
            return status;
        }
    }
    for (unsigned i = 0; i < c->slot_count; ++i) {
        c->slots[i].state = SLOT_FREE;
    }
    *gateway = (xlink_gateway_t){.config = c};
    return XLINK_OK;
}

static xlink_status_t clock_now(xlink_gateway_t* gateway, uint64_t* now) {
    *now = gateway->config->now(gateway->config->clock_context);
    if (*now < gateway->now_us) {
        return XLINK_INVALID;
    }
    gateway->now_us = *now;
    return XLINK_OK;
}

static bool current_rule(const xlink_gateway_rule_t* rule) {
    if (!rule || !rule->gateway || !rule->gateway->config) {
        return false;
    }
    const xlink_gateway_config_t* c = rule->gateway->config;
    for (unsigned i = 0; i < c->rule_count; ++i) {
        if (rule == &c->rules[i]) {
            return true;
        }
    }
    return false;
}

static xlink_status_t relay(const xlink_gateway_rule_t* rule,
                            xlink_delivery_token_t token, const uint8_t* data,
                            uint16_t size) {
    xlink_gateway_t* gateway = rule->gateway;
    const xlink_gateway_config_t* c = gateway->config;
    uint64_t now;
    xlink_status_t status = clock_now(gateway, &now);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t upstream_deadline = 0;
    status =
        rule->admit(rule->context, token, data, size, now, &upstream_deadline);
    if (status != XLINK_OK) {
        return status;
    }
    if (upstream_deadline <= now ||
        upstream_deadline - now <= rule->upstream_reply_us) {
        return XLINK_TIMEOUT;
    }
    uint64_t result_deadline = upstream_deadline - rule->upstream_reply_us;
    uint64_t deadline = result_deadline;
    if (deadline - now > rule->max_downstream_us) {
        deadline = now + rule->max_downstream_us;
    }
    const xlink_delivery_binding_t* binding =
        &rule->downstream->config->bindings[rule->downstream_binding];
    for (unsigned i = 0; i < c->slot_count; ++i) {
        xlink_gateway_slot_t* slot = &c->slots[i];
        if (slot->state != SLOT_FREE ||
            slot->response_capacity < binding->max_response) {
            continue;
        }
        xlink_delivery_token_t downstream;
        status =
            xlink_delivery_submit(rule->downstream, rule->downstream_binding,
                                  data, size, deadline, now, &downstream);
        if (status == XLINK_OK) {
            slot->upstream = token;
            slot->downstream = downstream;
            slot->rule = rule;
            slot->downstream_deadline_us = deadline;
            slot->result_deadline_us = result_deadline;
            slot->state = SLOT_WAITING;
        }
        return status;
    }
    return XLINK_BUSY;
}

xlink_status_t xlink_gateway_receive(void* context,
                                     xlink_delivery_token_t token,
                                     const uint8_t* data, uint16_t size) {
    const xlink_gateway_rule_t* rule = context;
    if (!current_rule(rule) || rule->gateway->closing ||
        !rule->upstream->config || !rule->downstream->config ||
        !rule->upstream->calling ||
        token.generation != rule->upstream->config->generation ||
        (size && !data)) {
        return XLINK_DENIED;
    }
    xlink_gateway_t* gateway = rule->gateway;
    if (gateway->calling) {
        return XLINK_BUSY;
    }
    gateway->calling = true;
    xlink_status_t status = relay(rule, token, data, size);
    gateway->calling = false;
    return status;
}

static uint8_t failure_code(xlink_status_t status) {
    switch (status) {
        case XLINK_TIMEOUT:
            return XLINK_GATEWAY_DOWNSTREAM_TIMEOUT;
        case XLINK_CANCELLED:
            return XLINK_GATEWAY_DOWNSTREAM_CANCELLED;
        case XLINK_NOT_FOUND:
            return XLINK_GATEWAY_DOWNSTREAM_UNREACHABLE;
        default:
            return XLINK_GATEWAY_DOWNSTREAM_FAILED;
    }
}

void xlink_gateway_complete(void* context, xlink_delivery_token_t token,
                            xlink_status_t status, uint8_t code,
                            const uint8_t* data, uint16_t size) {
    const xlink_gateway_rule_t* rule = context;
    if (!current_rule(rule) || !rule->downstream->calling) {
        return;
    }
    const xlink_gateway_config_t* c = rule->gateway->config;
    for (unsigned i = 0; i < c->slot_count; ++i) {
        xlink_gateway_slot_t* slot = &c->slots[i];
        if (slot->state != SLOT_WAITING || slot->rule != rule ||
            slot->downstream.generation != token.generation ||
            slot->downstream.id != token.id) {
            continue;
        }
        if (status != XLINK_OK) {
            code = failure_code(status);
            size = 0;
        } else if (size > slot->response_capacity || (size && !data)) {
            code = XLINK_GATEWAY_INVALID_RESULT;
            size = 0;
        }
        if (size) {
            memmove(slot->response, data, size);
        }
        slot->response_size = size;
        slot->code = code;
        slot->state = SLOT_READY;
        return;
    }
}

static xlink_status_t step_slot(const xlink_gateway_t* gateway,
                                xlink_gateway_slot_t* slot, uint64_t now) {
    if (slot->state == SLOT_WAITING) {
        if (!gateway->closing && now < slot->downstream_deadline_us) {
            return XLINK_NOT_FOUND;
        }
        /* Delivery invokes the terminal callback on cancellation. Its own
         * copy remains valid until the sender's independent last access. */
        xlink_status_t status = xlink_delivery_cancel(slot->rule->downstream,
                                                      slot->downstream, now);
        if (status == XLINK_NOT_FOUND) {
            slot->code = XLINK_GATEWAY_DOWNSTREAM_UNREACHABLE;
            slot->response_size = 0;
            slot->state = SLOT_READY;
            return XLINK_OK;
        }
        return status;
    }
    if (slot->state != SLOT_READY) {
        return XLINK_NOT_FOUND;
    }
    bool late = now >= slot->result_deadline_us;
    xlink_status_t status = xlink_delivery_resolve(
        slot->rule->upstream, slot->upstream,
        late ? XLINK_GATEWAY_UPSTREAM_DEADLINE : slot->code, slot->response,
        late ? 0 : slot->response_size, now);
    if (status == XLINK_OK || status == XLINK_NOT_FOUND) {
        slot->state = SLOT_FREE;
        return XLINK_OK;
    }
    return status;
}

xlink_status_t xlink_gateway_step(xlink_gateway_t* gateway, size_t budget,
                                  size_t* worked) {
    if (!gateway || !gateway->config || !worked) {
        return XLINK_INVALID;
    }
    if (gateway->calling) {
        return XLINK_BUSY;
    }
    *worked = 0;
    if (!budget) {
        return XLINK_OK;
    }
    const xlink_gateway_config_t* c = gateway->config;
    uint64_t now;
    gateway->calling = true;
    xlink_status_t status = clock_now(gateway, &now);
    if (status == XLINK_OK) {
        for (unsigned i = 0; i < c->slot_count && *worked < budget; ++i) {
            xlink_gateway_slot_t* slot = &c->slots[gateway->cursor];
            if (++gateway->cursor == c->slot_count) {
                gateway->cursor = 0;
            }
            xlink_status_t step = step_slot(gateway, slot, now);
            if (step == XLINK_NOT_FOUND) {
                continue;
            }
            ++*worked;
            if (step != XLINK_OK && step != XLINK_BUSY) {
                status = step;
                break;
            }
        }
    }
    gateway->calling = false;
    return status;
}

xlink_status_t xlink_gateway_close(xlink_gateway_t* gateway) {
    if (!gateway || !gateway->config) {
        return XLINK_INVALID;
    }
    if (gateway->calling) {
        return XLINK_BUSY;
    }
    gateway->closing = true;
    const xlink_gateway_config_t* c = gateway->config;
    for (unsigned i = 0; i < c->slot_count; ++i) {
        if (c->slots[i].state != SLOT_FREE) {
            return XLINK_BUSY;
        }
    }
    gateway->config = NULL;
    return XLINK_OK;
}
