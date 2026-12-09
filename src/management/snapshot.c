/**
 * \file            snapshot.c
 * \brief           Atomic policy publication and bounded discovery
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "snapshot_internal.h"

enum {
    AUTH_BITS = XLINK_MANAGEMENT_HOP | XLINK_MANAGEMENT_ENDPOINT,
    TRUST_BITS = AUTH_BITS | XLINK_MANAGEMENT_TRUSTED_LINK,
    KNOWN_BITS = TRUST_BITS | XLINK_MANAGEMENT_SOURCE_CLOCK
};

typedef struct {
    uintptr_t addr;
    size_t size;
} region_t;

_Static_assert(sizeof(xlink_management_rule_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_management_candidate_t) <= SIZE_MAX / UINT8_MAX,
               "management tables must fit the addressable target size");

static bool overlaps(region_t a, region_t b) {
    return a.size && b.size &&
           (a.addr <= b.addr ? b.addr - a.addr < a.size
                             : a.addr - b.addr < b.size);
}

static bool fits(region_t region) {
    return !region.size ||
           (region.addr && region.size - 1U <= UINTPTR_MAX - region.addr);
}

static bool tables_disjoint(const xlink_management_t* state,
                            const xlink_management_config_t* c,
                            const xlink_management_snapshot_t* s) {
    const region_t owner[] = {{(uintptr_t)state, sizeof(*state)},
                              {(uintptr_t)c, sizeof(*c)},
                              {(uintptr_t)c->candidates,
                               c->candidate_count * sizeof(*c->candidates)}};
    for (unsigned i = 0; i < sizeof(owner) / sizeof(owner[0]); ++i) {
        if (!fits(owner[i])) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (overlaps(owner[i], owner[j])) {
                return false;
            }
        }
    }
    if (!s) {
        return true;
    }
    const region_t input[] = {
        {(uintptr_t)s, sizeof(*s)},
        {(uintptr_t)s->nodes, s->node_count * sizeof(*s->nodes)},
        {(uintptr_t)s->endpoints, s->endpoint_count * sizeof(*s->endpoints)},
        {(uintptr_t)s->rules, s->rule_count * sizeof(*s->rules)}};
    for (unsigned i = 0; i < sizeof(input) / sizeof(input[0]); ++i) {
        if (!fits(input[i])) {
            return false;
        }
        for (unsigned j = 0; j < sizeof(owner) / sizeof(owner[0]); ++j) {
            if (overlaps(input[i], owner[j])) {
                return false;
            }
        }
    }
    return true;
}

static bool node_valid(const xlink_management_node_t* n) {
    return n->domain && n->node && n->generation;
}

static bool same_node(const xlink_management_node_t* a,
                      const xlink_management_node_t* b) {
    return a->domain == b->domain && a->node == b->node;
}

static bool same_address(const xlink_management_address_t* a,
                         const xlink_management_address_t* b) {
    return a->domain == b->domain && a->node == b->node &&
           a->endpoint == b->endpoint;
}

static bool same_activation(const xlink_management_address_t* a,
                            const xlink_management_address_t* b) {
    return same_address(a, b) && a->generation == b->generation;
}

static bool same_key(const xlink_management_key_t* a,
                     const xlink_management_key_t* b) {
    return a->subject == b->subject && a->association == b->association &&
           a->path == b->path && a->schema == b->schema &&
           a->operation == b->operation && a->kind == b->kind &&
           same_activation(&a->source, &b->source) &&
           same_activation(&a->target, &b->target);
}

static bool enrolled_node(const xlink_management_snapshot_t* plan,
                          const xlink_management_address_t* address) {
    for (unsigned i = 0; i < plan->node_count; ++i) {
        const xlink_management_node_t* node = &plan->nodes[i];
        if (node->domain == address->domain && node->node == address->node &&
            node->generation == address->generation) {
            return true;
        }
    }
    return false;
}

static bool enrolled_endpoint(const xlink_management_snapshot_t* plan,
                              const xlink_management_address_t* address,
                              uint16_t schema) {
    for (unsigned i = 0; i < plan->endpoint_count; ++i) {
        const xlink_management_endpoint_t* available = &plan->endpoints[i];
        if (available->schema == schema &&
            same_activation(&available->address, address)) {
            return true;
        }
    }
    return false;
}

static xlink_status_t valid_shape(const xlink_management_t* state,
                                  const xlink_management_config_t* c,
                                  const xlink_management_snapshot_t* plan) {
    if (plan && (plan->node_count > c->max_nodes ||
                 plan->endpoint_count > c->max_endpoints ||
                 plan->rule_count > c->max_rules)) {
        return XLINK_NO_SPACE;
    }
    return tables_disjoint(state, c, plan) ? XLINK_OK : XLINK_INVALID;
}

static xlink_status_t validate(const xlink_management_config_t* c,
                               const xlink_management_snapshot_t* plan) {
    for (unsigned i = 0; i < plan->node_count; ++i) {
        if (!node_valid(&plan->nodes[i])) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (same_node(&plan->nodes[i], &plan->nodes[j])) {
                return XLINK_DUPLICATE;
            }
        }
    }
    for (unsigned i = 0; i < plan->endpoint_count; ++i) {
        const xlink_management_endpoint_t* e = &plan->endpoints[i];
        if (!e->schema || !e->address.endpoint ||
            !enrolled_node(plan, &e->address)) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (same_address(&e->address, &plan->endpoints[j].address)) {
                return XLINK_DUPLICATE;
            }
        }
    }
    for (unsigned i = 0; i < plan->rule_count; ++i) {
        const xlink_management_rule_t* rule = &plan->rules[i];
        const xlink_management_key_t* key = &rule->key;
        if (!key->subject || !key->path || !key->operation || !key->kind ||
            rule->not_before_us >= rule->expires_us ||
            (rule->requirements & ~KNOWN_BITS) ||
            !(rule->requirements & TRUST_BITS) ||
            (!!(rule->requirements & AUTH_BITS) != (key->association != 0)) ||
            !enrolled_endpoint(plan, &key->source, key->schema) ||
            !enrolled_endpoint(plan, &key->target, key->schema)) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (same_key(key, &plan->rules[j].key)) {
                return XLINK_DUPLICATE;
            }
        }
    }
    return c->validate(c->context, plan);
}

static xlink_status_t enter(xlink_management_t* state, uint64_t now) {
    if (!state) {
        return XLINK_INVALID;
    }
    if (state->calling) {
        return XLINK_BUSY;
    }
    if (!state->config || now < state->now_us) {
        return XLINK_INVALID;
    }
    state->now_us = now;
    return XLINK_OK;
}

xlink_status_t xlink_management_init(xlink_management_t* state,
                                     const xlink_management_config_t* c,
                                     uint64_t now) {
    if (!state || !c || !c->validate ||
        (c->candidate_count && (!c->candidates || !c->candidate_max_age_us)) ||
        (c->static_snapshot && c->static_snapshot->version)) {
        return XLINK_INVALID;
    }
    if (state->config || state->calling) {
        return XLINK_BUSY;
    }
    xlink_status_t status = valid_shape(state, c, c->static_snapshot);
    if (status != XLINK_OK) {
        return status;
    }
    if (c->static_snapshot) {
        state->calling = true;
        status = validate(c, c->static_snapshot);
        state->calling = false;
        if (status != XLINK_OK) {
            return status;
        }
    }
    for (unsigned i = 0; i < c->candidate_count; ++i) {
        c->candidates[i].expires_us = 0;
    }
    *state = (xlink_management_t){
        .config = c, .version = c->recovered_version, .now_us = now};
    return XLINK_OK;
}

static xlink_status_t candidate_shape(const xlink_management_t* state,
                                      const xlink_management_snapshot_t* plan,
                                      const uint8_t* proof, size_t proof_size,
                                      uint64_t now) {
    const xlink_management_config_t* c = state->config;
    if (!plan || (proof_size && !proof)) {
        return XLINK_INVALID;
    }
    if (!c->verify || state->update_blocked ||
        plan->version <= state->version) {
        return XLINK_DENIED;
    }
    if (now >= plan->expires_us) {
        return XLINK_TIMEOUT;
    }
    if (proof_size > c->max_proof_size) {
        return XLINK_NO_SPACE;
    }
    return valid_shape(state, c, plan);
}

static xlink_status_t verified(const xlink_management_t* state,
                               const xlink_management_snapshot_t* plan,
                               const uint8_t* proof, size_t proof_size,
                               uint64_t now) {
    const xlink_management_config_t* c = state->config;
    xlink_status_t status = c->verify(c->context, plan, proof, proof_size, now);
    if (status != XLINK_OK) {
        return status;
    }
    status = validate(c, plan);
    if (status != XLINK_OK || !state->active) {
        return status;
    }
    for (unsigned i = 0; i < plan->node_count; ++i) {
        const xlink_management_node_t* current = &plan->nodes[i];
        for (unsigned j = 0; j < state->active->node_count; ++j) {
            const xlink_management_node_t* old = &state->active->nodes[j];
            if (current->generation < old->generation &&
                same_node(current, old)) {
                return XLINK_DENIED;
            }
        }
    }
    return XLINK_OK;
}

xlink_status_t
xlink_management_check(xlink_management_t* state,
                       const xlink_management_snapshot_t* candidate,
                       const uint8_t* proof, size_t proof_size, uint64_t now) {
    xlink_status_t status = enter(state, now);
    if (status == XLINK_OK) {
        status = candidate_shape(state, candidate, proof, proof_size, now);
    }
    if (status != XLINK_OK) {
        return status;
    }
    state->calling = true;
    status = verified(state, candidate, proof, proof_size, now);
    state->calling = false;
    return status;
}

xlink_status_t xlink_management_commit(
    xlink_management_t* state, const xlink_management_snapshot_t* candidate,
    const uint8_t* proof, size_t proof_size, uint64_t now,
    const xlink_management_snapshot_t** retired, const void* owner) {
    xlink_status_t status = enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (!retired) {
        return XLINK_INVALID;
    }
    if (state->staged_owner != owner) {
        return XLINK_BUSY;
    }
    status = candidate_shape(state, candidate, proof, proof_size, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_management_config_t* c = state->config;
    state->calling = true;
    status = verified(state, candidate, proof, proof_size, now);
    if (status == XLINK_OK && c->store) {
        status = c->store(c->context, state->version, candidate->version);
        /* BUSY guarantees no write. Other provider failures cannot be retried
         * under an uncertain watermark, even if the provider becomes ready. */
        state->update_blocked = status != XLINK_OK && status != XLINK_BUSY;
    }
    state->calling = false;
    if (status == XLINK_OK) {
        *retired = state->active;
        state->active = candidate;
        state->version = candidate->version;
    }
    return status;
}

xlink_status_t
xlink_management_install(xlink_management_t* state,
                         const xlink_management_snapshot_t* candidate,
                         const uint8_t* proof, size_t proof_size, uint64_t now,
                         const xlink_management_snapshot_t** retired) {
    return xlink_management_commit(state, candidate, proof, proof_size, now,
                                   retired, NULL);
}

static bool valid_interval(const xlink_management_rule_t* rule,
                           const xlink_management_time_t* timing,
                           uint64_t now) {
    const xlink_time_interval_t local = {.lower_us = now, .upper_us = now};
    return xlink_time_check_credential(rule->credential_clock ? timing : &local,
                                       rule->not_before_us,
                                       rule->expires_us) == XLINK_OK;
}

xlink_status_t xlink_management_authorize(xlink_management_t* state,
                                          const xlink_management_request_t* r,
                                          uint64_t now, uint64_t* version) {
    xlink_status_t status = enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (!r || !version || r->scope > XLINK_MANAGEMENT_STATIC ||
        (r->protection & ~KNOWN_BITS) ||
        (!!(r->protection & AUTH_BITS) != (r->key.association != 0))) {
        return XLINK_INVALID;
    }
    const xlink_management_snapshot_t* plan =
        r->scope == XLINK_MANAGEMENT_MANAGED ? state->active
                                             : state->config->static_snapshot;
    if (!plan || (plan->expires_us && now >= plan->expires_us)) {
        return XLINK_DENIED;
    }
    for (unsigned i = 0; i < plan->rule_count; ++i) {
        const xlink_management_rule_t* rule = &plan->rules[i];
        if (same_key(&rule->key, &r->key) &&
            (r->protection & rule->requirements) == rule->requirements &&
            r->payload_size <= rule->max_payload &&
            valid_interval(rule, r->credential_time, now)) {
            *version = plan->version;
            return XLINK_OK;
        }
    }
    return XLINK_DENIED;
}

xlink_status_t xlink_management_observe(xlink_management_t* state,
                                        const xlink_management_node_t* node,
                                        uint32_t capabilities, uint32_t lease,
                                        uint64_t now) {
    xlink_status_t status = enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_management_config_t* c = state->config;
    if (!c->candidate_count) {
        return XLINK_UNSUPPORTED;
    }
    if (!node || !node_valid(node) || !lease ||
        lease > c->candidate_max_age_us || lease > UINT64_MAX - now) {
        return XLINK_INVALID;
    }
    xlink_management_candidate_t* slot = NULL;
    for (unsigned i = 0; i < c->candidate_count; ++i) {
        xlink_management_candidate_t* seen = &c->candidates[i];
        if (now >= seen->expires_us) {
            if (!slot) {
                slot = seen;
            }
        } else if (seen->node.generation == node->generation &&
                   same_node(&seen->node, node)) {
            slot = seen;
            break;
        }
    }
    if (!slot) {
        return XLINK_BUSY;
    }
    /* Discovery data lives in separate storage. No policy path reads it. */
    *slot = (xlink_management_candidate_t){
        .node = *node, .expires_us = now + lease, .capabilities = capabilities};
    return XLINK_OK;
}

xlink_status_t xlink_management_candidate(xlink_management_t* state,
                                          uint8_t slot, uint64_t now,
                                          xlink_management_candidate_t* out) {
    xlink_status_t status = enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (!out || slot >= state->config->candidate_count) {
        return XLINK_INVALID;
    }
    const xlink_management_candidate_t* seen = &state->config->candidates[slot];
    if (now >= seen->expires_us) {
        return XLINK_NOT_FOUND;
    }
    *out = *seen;
    return XLINK_OK;
}

xlink_status_t
xlink_management_close(xlink_management_t* state, uint64_t now,
                       const xlink_management_snapshot_t** retired) {
    xlink_status_t status = enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (!retired) {
        return XLINK_INVALID;
    }
    if (state->staged_owner) {
        return XLINK_BUSY;
    }
    *retired = state->active;
    *state = (xlink_management_t){0};
    return XLINK_OK;
}
