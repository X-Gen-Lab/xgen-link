/**
 * \file            router.c
 * \brief           Static route selection and bounded deferred packet ownership
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "router_internal.h"

#ifndef XLINK_NETWORK_PROTECTED
#define XLINK_NETWORK_PROTECTED 0
#endif

#if XLINK_NETWORK_PROTECTED
#include <xlink/codec/protected.h>
#endif

#include <string.h>

enum { LINK_LIMIT = 31, MANIFEST_AREAS = 10 };

typedef struct {
    const void* data;
    size_t size;
    bool writable;
} area_t;

_Static_assert(sizeof(xlink_router_flow_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_router_slot_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_router_group_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_router_route_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_router_node_t) <= SIZE_MAX / UINT8_MAX &&
                   sizeof(xlink_router_seen_t) <= SIZE_MAX / UINT8_MAX,
               "router tables exceed the native size type");

static area_t area(const xlink_router_t* router, const xlink_router_config_t* c,
                   unsigned i) {
    switch (i) {
        case 0:
            return (area_t){router, sizeof(*router), true};
        case 1:
            return (area_t){c, sizeof(*c), false};
        case 2:
            return (area_t){c->links, c->link_count * sizeof(*c->links), false};
        case 3:
            return (area_t){c->link_states,
                            c->link_count * sizeof(*c->link_states), true};
        case 4:
            return (area_t){c->nodes, c->node_count * sizeof(*c->nodes), true};
        case 5:
            return (area_t){c->flows, c->flow_count * sizeof(*c->flows), false};
        case 6:
            return (area_t){c->routes, c->route_count * sizeof(*c->routes),
                            false};
        case 7:
            return (area_t){c->groups, c->group_count * sizeof(*c->groups),
                            false};
        case 8:
            return (area_t){c->slots, c->slot_count * sizeof(*c->slots), true};
        case 9:
            return (area_t){c->seen, c->seen_count * sizeof(*c->seen), true};
        default:
            break;
    }
    i -= MANIFEST_AREAS;
    if (i < c->group_count) {
        const xlink_router_group_t* g = &c->groups[i];
        return (area_t){g->branches, g->branch_count * sizeof(*g->branches),
                        false};
    }
    const xlink_router_slot_t* s = &c->slots[i - c->group_count];
    return (area_t){s->data, s->capacity, true};
}

static bool disjoint(const xlink_router_t* router,
                     const xlink_router_config_t* c) {
    unsigned count = MANIFEST_AREAS + (unsigned)c->group_count + c->slot_count;
    for (unsigned i = 0; i < count; ++i) {
        const area_t a = area(router, c, i);
        uintptr_t p = (uintptr_t)a.data;
        if (!a.size) {
            continue;
        }
        if (!p || a.size - 1U > UINTPTR_MAX - p) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            const area_t b = area(router, c, j);
            uintptr_t q = (uintptr_t)b.data;
            if ((a.writable || b.writable) && b.size &&
                (p <= q ? q - p < a.size : p - q < b.size)) {
                return false;
            }
        }
    }
    return true;
}

static bool grouped(uint8_t kind) {
    return kind == XLINK_CANONICAL_GROUP_SAMPLE ||
           kind == XLINK_CANONICAL_GROUP_EVENT;
}

static xlink_router_node_t* node(const xlink_router_config_t* c, uint16_t id) {
    for (unsigned i = 0; i < c->node_count; ++i) {
        if (c->nodes[i].node == id) {
            return &c->nodes[i];
        }
    }
    return NULL;
}

static xlink_status_t validate_links(const xlink_router_config_t* c) {
    for (unsigned i = 0; i < c->link_count; ++i) {
        const xlink_router_link_t* link = &c->links[i];
        const xlink_router_link_state_t* state = &c->link_states[i];
        if (!link->interface_id || !link->peer || !link->max_record ||
            (state->up && !state->generation) ||
            (!!state->expires_us != !!state->service_us) ||
            (!state->up && state->expires_us)) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (link->interface_id == c->links[j].interface_id &&
                link->peer == c->links[j].peer) {
                return XLINK_DUPLICATE;
            }
        }
    }
    for (unsigned i = 0; i < c->node_count; ++i) {
        const xlink_router_node_t* n = &c->nodes[i];
        if (!n->node || !n->accept || (n->active && !n->generation)) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (c->nodes[j].node == n->node) {
                return XLINK_DUPLICATE;
            }
        }
    }
    return XLINK_OK;
}

static bool contains(uint16_t first, uint16_t last, uint16_t address) {
    return first <= address && address <= last;
}

static xlink_status_t validate_flows(const xlink_router_config_t* c) {
    uint32_t ingress =
        ((UINT32_C(1) << c->link_count) - 1U) | XLINK_ROUTER_LOCAL_ORIGIN;
    for (unsigned i = 0; i < c->flow_count; ++i) {
        const xlink_router_flow_t* f = &c->flows[i];
#if XLINK_NETWORK_PROTECTED
        const uint8_t supported = XLINK_TRANSPORT_TRUSTED_LINK |
                                  XLINK_TRANSPORT_REQUIRE_AUTH |
                                  XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK;
        bool protected = (f->requirements & XLINK_TRANSPORT_REQUIRE_AUTH) != 0;
        if ((f->requirements & ~supported) ||
            (protected ? grouped(f->kind)
                       : f->requirements != XLINK_TRANSPORT_TRUSTED_LINK)) {
            return XLINK_UNSUPPORTED;
        }
#else
        if (f->requirements != XLINK_TRANSPORT_TRUSTED_LINK) {
            return XLINK_UNSUPPORTED;
        }
#endif
        size_t minimum;
        xlink_status_t status = xlink_canonical_size(f->kind, 0, &minimum);
        if (status != XLINK_OK) {
            return status;
        }
#if XLINK_NETWORK_PROTECTED
        if (protected) {
            minimum += XLINK_PROTECTED_OVERHEAD;
            if (f->requirements & XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK) {
                minimum += XLINK_PROTECTED_STAMP_OVERHEAD;
            }
        }
#endif
        if (!f->source || !f->source_endpoint || !f->destination_first ||
            !f->destination_endpoint ||
            f->destination_last < f->destination_first || !f->id ||
            !f->max_residence_us || !f->ingress || (f->ingress & ~ingress) ||
            f->max_record < minimum || f->traffic_class > 3U ||
            (grouped(f->kind) && f->destination_first != f->destination_last)) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            const xlink_router_flow_t* prior = &c->flows[j];
            if (f->id == prior->id ||
                (f->source == prior->source &&
                 f->source_endpoint == prior->source_endpoint &&
                 f->destination_endpoint == prior->destination_endpoint &&
                 f->kind == prior->kind &&
                 f->traffic_class == prior->traffic_class &&
                 f->destination_first <= prior->destination_last &&
                 prior->destination_first <= f->destination_last)) {
                return XLINK_DUPLICATE;
            }
        }
    }
    return XLINK_OK;
}

static xlink_status_t validate_routes(const xlink_router_config_t* c) {
    for (unsigned i = 0; i < c->route_count; ++i) {
        const xlink_router_route_t* r = &c->routes[i];
        if (r->flow >= c->flow_count || grouped(c->flows[r->flow].kind) ||
            r->link >= c->link_count || !r->id || r->last < r->first ||
            (!r->first && r->last)) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (r->id == c->routes[j].id) {
                return XLINK_DUPLICATE;
            }
        }
    }
    for (unsigned i = 0; i < c->group_count; ++i) {
        const xlink_router_group_t* g = &c->groups[i];
        if (g->flow >= c->flow_count || !grouped(c->flows[g->flow].kind) ||
            !g->generation || !g->branch_count ||
            g->branch_count > c->slot_count ||
            g->residence_us < c->flows[g->flow].max_residence_us) {
            return XLINK_INVALID;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (g->flow == c->groups[j].flow) {
                return XLINK_DUPLICATE;
            }
        }
        for (unsigned j = 0; j < g->branch_count; ++j) {
            const xlink_router_branch_t* b = &g->branches[j];
            if (b->link == XLINK_ROUTER_LOCAL
                    ? !node(c, b->node)
                    : (b->link >= c->link_count || b->node)) {
                return XLINK_INVALID;
            }
            for (unsigned k = 0; k < j; ++k) {
                if (b->link == g->branches[k].link &&
                    b->node == g->branches[k].node) {
                    return XLINK_DUPLICATE;
                }
            }
        }
    }
    return XLINK_OK;
}

xlink_status_t xlink_router_init(xlink_router_t* router,
                                 const xlink_router_config_t* c, uint64_t now) {
    if (!router || !c || !c->domain || !c->retry_us || !c->flows ||
        !c->flow_count || !c->slots || !c->slot_count ||
        c->link_count > LINK_LIMIT ||
        (c->link_count && (!c->links || !c->link_states || !c->send)) ||
        (c->node_count && !c->nodes) || (c->route_count && !c->routes) ||
        (c->group_count && (!c->groups || !c->seen_count)) ||
        (c->seen_count && !c->seen)) {
        return XLINK_INVALID;
    }
    if (router->config) {
        return XLINK_BUSY;
    }
    if (!disjoint(router, c)) {
        return XLINK_INVALID;
    }
    xlink_status_t status = validate_links(c);
    if (status == XLINK_OK) {
        status = validate_flows(c);
    }
    if (status == XLINK_OK) {
        status = validate_routes(c);
    }
    if (status != XLINK_OK) {
        return status;
    }
    for (unsigned i = 0; i < c->slot_count; ++i) {
        if (!c->slots[i].capacity) {
            return XLINK_INVALID;
        }
    }
    for (unsigned i = 0; i < c->slot_count; ++i) {
        c->slots[i].size = 0;
        c->slots[i].reserved = false;
    }
    for (unsigned i = 0; i < c->seen_count; ++i) {
        c->seen[i].generation = 0;
    }
    *router = (xlink_router_t){.config = c, .now_us = now};
    return XLINK_OK;
}

static xlink_status_t enter(xlink_router_t* router, uint64_t now) {
    if (!router || !router->config || now < router->now_us) {
        return XLINK_INVALID;
    }
    if (router->calling) {
        return XLINK_BUSY;
    }
    router->now_us = now;
    return XLINK_OK;
}

static uint64_t after(uint64_t now, uint32_t duration) {
    return duration > UINT64_MAX - now ? UINT64_MAX : now + duration;
}

static bool split_horizon(const xlink_router_config_t* c, uint8_t ingress,
                          uint8_t egress) {
    if (ingress == XLINK_ROUTER_LOCAL) {
        return true;
    }
    const xlink_router_link_t* from = &c->links[ingress];
    const xlink_router_link_t* to = &c->links[egress];
    return ingress != egress && (from->interface_id != to->interface_id ||
                                 (from->shared_bus && to->shared_bus));
}

static bool link_live(const xlink_router_link_state_t* link, uint64_t now) {
    return link->up && (!link->expires_us || now < link->expires_us);
}

static uint64_t capped(uint64_t deadline, uint64_t ceiling) {
    return ceiling && ceiling < deadline ? ceiling : deadline;
}

static bool slack(const xlink_router_link_state_t* link, uint64_t deadline,
                  uint64_t now) {
    return now < deadline &&
           (!link->service_us || link->service_us < deadline - now);
}

static bool available(const xlink_router_config_t* c, uint8_t link,
                      const xlink_router_flow_t* f, uint64_t now) {
    return link_live(&c->link_states[link], now) && c->links[link].trusted &&
           f->max_record <= c->links[link].max_record;
}

static uint32_t span(const xlink_router_route_t* route) {
    return route->first ? (uint32_t)route->last - route->first : UINT32_MAX;
}

static bool preferred(const xlink_router_route_t* route,
                      const xlink_router_route_t* current) {
    if (!current || span(route) < span(current)) {
        return true;
    }
    if (span(route) != span(current)) {
        return false;
    }
    return route->cost < current->cost ||
           (route->cost == current->cost && route->id < current->id);
}

static const xlink_router_route_t* select_route(const xlink_router_config_t* c,
                                                uint8_t flow, uint8_t ingress,
                                                uint16_t target, uint64_t now,
                                                uint64_t deadline) {
    const xlink_router_route_t* best = NULL;
    for (unsigned i = 0; i < c->route_count; ++i) {
        const xlink_router_route_t* r = &c->routes[i];
        const xlink_router_link_state_t* link = &c->link_states[r->link];
        uint64_t until =
            capped(capped(deadline, r->expires_us), link->expires_us);
        if (r->flow == flow &&
            (!r->first || contains(r->first, r->last, target)) &&
            split_horizon(c, ingress, r->link) &&
            available(c, r->link, &c->flows[flow], now) &&
            slack(link, until, now) && preferred(r, best)) {
            best = r;
        }
    }
    return best;
}

static xlink_status_t reserve(const xlink_router_config_t* c, uint8_t flow,
                              uint8_t link, uint8_t target, uint64_t generation,
                              uint16_t size, uint64_t deadline, uint64_t now) {
    if (link != XLINK_ROUTER_LOCAL) {
        const xlink_router_link_state_t* state = &c->link_states[link];
        deadline = capped(deadline, state->expires_us);
        if (!slack(state, deadline, now)) {
            return XLINK_TIMEOUT;
        }
    }
    bool fits = false;
    for (unsigned i = 0; i < c->slot_count; ++i) {
        xlink_router_slot_t* s = &c->slots[i];
        if (size > s->capacity) {
            continue;
        }
        fits = true;
        if (s->size || s->reserved) {
            continue;
        }
        s->reserved = true;
        s->flow = flow;
        s->link = link;
        s->node_index = target;
        s->generation = generation;
        s->deadline_us = deadline;
        s->due_us = now;
        return XLINK_OK;
    }
    return fits ? XLINK_BUSY : XLINK_NO_SPACE;
}

static xlink_status_t publish(const xlink_router_config_t* c,
                              const uint8_t* data, uint16_t size,
                              const xlink_canonical_hop_t* hop, bool transit) {
    const uint8_t* forwarded = NULL;
    xlink_status_t status = XLINK_OK;
    for (unsigned i = 0; i < c->slot_count; ++i) {
        xlink_router_slot_t* s = &c->slots[i];
        if (!s->reserved) {
            continue;
        }
        bool decrement = transit && s->link != XLINK_ROUTER_LOCAL;
        memcpy(s->data, decrement && forwarded ? forwarded : data, size);
        if (decrement && !forwarded) {
            status = xlink_canonical_forward(s->data, size, hop);
            if (status != XLINK_OK) {
                break;
            }
            forwarded = s->data;
        }
    }
    for (unsigned i = 0; i < c->slot_count; ++i) {
        xlink_router_slot_t* s = &c->slots[i];
        if (s->reserved) {
            s->size = status == XLINK_OK ? size : 0;
            s->reserved = false;
        }
    }
    return status;
}

static xlink_status_t group_reserve(const xlink_router_config_t* c,
                                    const xlink_router_group_t* g,
                                    const xlink_canonical_hop_t* hop,
                                    uint8_t link, uint16_t size,
                                    uint64_t deadline, uint64_t now) {
    bool selected = false;
    for (unsigned i = 0; i < g->branch_count; ++i) {
        const xlink_router_branch_t* b = &g->branches[i];
        uint64_t generation;
        uint8_t target = 0;
        if (b->link == XLINK_ROUTER_LOCAL) {
            const xlink_router_node_t* local = node(c, b->node);
            if (!local || !local->active) {
                return XLINK_DENIED;
            }
            generation = local->generation;
            target = (uint8_t)(local - c->nodes);
        } else {
            if ((link != XLINK_ROUTER_LOCAL && !hop->remaining_hops) ||
                !split_horizon(c, link, b->link)) {
                continue;
            }
            if (!available(c, b->link, &c->flows[g->flow], now)) {
                return XLINK_DENIED;
            }
            generation = c->link_states[b->link].generation;
        }
        xlink_status_t status = reserve(c, g->flow, b->link, target, generation,
                                        size, deadline, now);
        if (status != XLINK_OK) {
            return status;
        }
        selected = true;
    }
    return selected ? XLINK_OK : XLINK_NOT_FOUND;
}

static xlink_status_t group_ingress(const xlink_router_config_t* c,
                                    uint8_t flow, uint8_t link,
                                    const uint8_t* data, uint16_t size,
                                    const xlink_canonical_hop_t* hop,
                                    uint64_t deadline, uint64_t now) {
    const xlink_router_group_t* group = NULL;
    for (unsigned i = 0; i < c->group_count; ++i) {
        if (c->groups[i].flow == flow) {
            group = &c->groups[i];
            break;
        }
    }
    if (!group || hop->target_generation != group->generation) {
        return XLINK_DENIED;
    }
    xlink_router_seen_t* free = NULL;
    for (unsigned i = 0; i < c->seen_count; ++i) {
        xlink_router_seen_t* s = &c->seen[i];
        if (!s->generation || now > s->retain_us) {
            if (!free) {
                free = s;
            }
        } else if (s->generation == hop->source_generation &&
                   s->source == hop->source && s->group == hop->destination &&
                   s->kind == hop->kind && s->serial == hop->serial &&
                   (hop->kind != XLINK_CANONICAL_GROUP_SAMPLE ||
                    s->flow == flow)) {
            return XLINK_DUPLICATE;
        }
    }
    if (!free) {
        return XLINK_BUSY;
    }
    xlink_status_t status =
        group_reserve(c, group, hop, link, size, deadline, now);
    if (status != XLINK_OK) {
        for (unsigned i = 0; i < c->slot_count; ++i) {
            c->slots[i].reserved = false;
        }
        return status;
    }
    status = publish(c, data, size, hop, link != XLINK_ROUTER_LOCAL);
    if (status == XLINK_OK) {
        *free =
            (xlink_router_seen_t){.generation = hop->source_generation,
                                  .serial = hop->serial,
                                  .retain_us = after(now, group->residence_us),
                                  .group = hop->destination,
                                  .source = hop->source,
                                  .kind = hop->kind,
                                  .flow = flow};
    }
    return status;
}

static xlink_status_t unicast_ingress(const xlink_router_config_t* c,
                                      uint8_t flow, uint8_t link,
                                      const uint8_t* data, uint16_t size,
                                      const xlink_canonical_hop_t* hop,
                                      uint64_t deadline, uint64_t now) {
    xlink_status_t status;
    const xlink_router_node_t* local = node(c, hop->destination);
    if (local) {
#if XLINK_NETWORK_PROTECTED
        if (c->flows[flow].requirements & XLINK_TRANSPORT_REQUIRE_AUTH) {
            return XLINK_DENIED;
        }
#endif
        if (!local->active || local->generation != hop->target_generation) {
            return XLINK_DENIED;
        }
        status =
            reserve(c, flow, XLINK_ROUTER_LOCAL, (uint8_t)(local - c->nodes),
                    local->generation, size, deadline, now);
    } else {
        if (link != XLINK_ROUTER_LOCAL && !hop->remaining_hops) {
            return XLINK_DENIED;
        }
        const xlink_router_route_t* route =
            select_route(c, flow, link, hop->destination, now, deadline);
        if (!route) {
            return XLINK_NOT_FOUND;
        }
        deadline = capped(deadline, route->expires_us);
        status = reserve(c, flow, route->link, 0,
                         c->link_states[route->link].generation, size, deadline,
                         now);
    }
    return status == XLINK_OK
               ? publish(c, data, size, hop, link != XLINK_ROUTER_LOCAL)
               : status;
}

#if XLINK_NETWORK_PROTECTED
static xlink_status_t inspect(const uint8_t* data, uint16_t size,
                              xlink_canonical_hop_t* hop, uint8_t* format) {
    if (!data || size < 2U ||
        (data[1] != XLINK_PROTECTED_HOP && data[1] != XLINK_PROTECTED_END)) {
        *format = 0;
        return xlink_canonical_inspect(data, size, hop);
    }
    if (data[1] == XLINK_PROTECTED_HOP) {
        return XLINK_UNSUPPORTED;
    }
    xlink_protected_view_t view;
    xlink_status_t status = xlink_protected_inspect(data, size, &view);
    if (status == XLINK_OK) {
        *hop = view.hop;
        *format = XLINK_TRANSPORT_REQUIRE_AUTH;
        if (view.stamp.epoch) {
            *format |= XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK;
        }
    }
    return status;
}
#endif

xlink_status_t xlink_router_ingress(xlink_router_t* router, uint8_t link,
                                    uint64_t generation, const uint8_t* data,
                                    uint16_t size, uint64_t deadline,
                                    uint64_t now) {
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (now >= deadline) {
        return XLINK_TIMEOUT;
    }
    const xlink_router_config_t* c = router->config;
    if (link == XLINK_ROUTER_LOCAL
            ? generation != 0
            : (link >= c->link_count ||
               !link_live(&c->link_states[link], now) ||
               !c->links[link].trusted || size > c->links[link].max_record ||
               generation != c->link_states[link].generation)) {
        return XLINK_DENIED;
    }
    if (link != XLINK_ROUTER_LOCAL) {
        deadline = capped(deadline, c->link_states[link].expires_us);
    }
    xlink_canonical_hop_t hop;
#if XLINK_NETWORK_PROTECTED
    uint8_t format;
    status = inspect(data, size, &hop, &format);
#else
    status = xlink_canonical_inspect(data, size, &hop);
#endif
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_router_node_t* source = node(c, hop.source);
    if (hop.domain != c->domain ||
        (link == XLINK_ROUTER_LOCAL
             ? (!source || !source->active ||
                source->generation != hop.source_generation)
             : source != NULL)) {
        return XLINK_DENIED;
    }
    uint32_t ingress = link == XLINK_ROUTER_LOCAL ? XLINK_ROUTER_LOCAL_ORIGIN
                                                  : UINT32_C(1) << link;
    for (unsigned i = 0; i < c->flow_count; ++i) {
        const xlink_router_flow_t* f = &c->flows[i];
        if (f->kind != hop.kind || f->source != hop.source ||
            f->source_endpoint != hop.source_endpoint ||
            f->destination_endpoint != hop.destination_endpoint ||
            f->traffic_class != hop.traffic_class ||
            !contains(f->destination_first, f->destination_last,
                      hop.destination)) {
            continue;
        }
        if (!(f->ingress & ingress) || size > f->max_record ||
            (f->source_generation &&
             f->source_generation != hop.source_generation)) {
            return XLINK_DENIED;
        }
#if XLINK_NETWORK_PROTECTED
        uint8_t needed =
            f->requirements & (XLINK_TRANSPORT_REQUIRE_AUTH |
                               XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK);
        if ((needed & format) != needed ||
            ((needed ^ format) & XLINK_TRANSPORT_REQUIRE_AUTH)) {
            return XLINK_DENIED;
        }
#endif
        uint64_t bound = after(now, f->max_residence_us);
        if (bound < deadline) {
            deadline = bound;
        }
        return grouped(f->kind) ? group_ingress(c, (uint8_t)i, link, data, size,
                                                &hop, deadline, now)
                                : unicast_ingress(c, (uint8_t)i, link, data,
                                                  size, &hop, deadline, now);
    }
    return XLINK_DENIED;
}

static bool still_live(const xlink_router_config_t* c,
                       const xlink_router_slot_t* s, uint64_t now) {
    if (s->link != XLINK_ROUTER_LOCAL) {
        const xlink_router_link_state_t* link = &c->link_states[s->link];
        return link_live(link, now) && link->generation == s->generation;
    }
    const xlink_router_node_t* local = &c->nodes[s->node_index];
    return local->active && local->generation == s->generation;
}

static void report(const xlink_router_config_t* c, xlink_router_slot_t* s,
                   xlink_status_t status) {
    s->size = 0;
    if (c->report) {
        uint16_t target =
            s->link == XLINK_ROUTER_LOCAL ? c->nodes[s->node_index].node : 0;
        c->report(c->report_context, c->flows[s->flow].id, s->link, target,
                  status);
    }
}

static void offer(const xlink_router_config_t* c, xlink_router_slot_t* s,
                  uint64_t now) {
    xlink_status_t status;
    if (now >= s->deadline_us) {
        status = XLINK_TIMEOUT;
    } else if (!still_live(c, s, now)) {
        status = XLINK_DENIED;
    } else if (s->link == XLINK_ROUTER_LOCAL) {
        const xlink_router_node_t* local = &c->nodes[s->node_index];
        xlink_canonical_record_t record;
        status = xlink_canonical_decode(s->data, s->size, &record);
        if (status == XLINK_OK) {
            status = local->accept(local->context, &record, now);
        }
    } else if (slack(&c->link_states[s->link], s->deadline_us, now)) {
        status = c->send(c->send_context, &c->links[s->link], s->generation,
                         s->data, s->size, s->deadline_us);
    } else {
        status = XLINK_TIMEOUT;
    }
    if (status == XLINK_BUSY) {
        s->due_us = after(now, c->retry_us);
    } else {
        report(c, s, status);
    }
}

xlink_status_t xlink_router_step(xlink_router_t* router, uint64_t now,
                                 size_t budget, size_t* worked) {
    if (!worked) {
        return XLINK_INVALID;
    }
    *worked = 0;
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_router_config_t* c = router->config;
    router->calling = true;
    for (unsigned i = 0; i < c->slot_count && *worked < budget; ++i) {
        xlink_router_slot_t* s = &c->slots[router->cursor];
        ++router->cursor;
        if (router->cursor == c->slot_count) {
            router->cursor = 0;
        }
        if (s->size && (now >= s->due_us || now >= s->deadline_us ||
                        !still_live(c, s, now))) {
            offer(c, s, now);
            ++*worked;
        }
    }
    router->calling = false;
    return XLINK_OK;
}

bool xlink_router_next(const xlink_router_t* router, uint64_t now,
                       uint64_t* wake) {
    if (!router || !router->config || !wake || now < router->now_us) {
        return false;
    }
    const xlink_router_config_t* c = router->config;
    bool found = false;
    uint64_t next = UINT64_MAX;
    for (unsigned i = 0; i < c->slot_count; ++i) {
        const xlink_router_slot_t* s = &c->slots[i];
        if (s->size) {
            uint64_t due =
                s->due_us < s->deadline_us ? s->due_us : s->deadline_us;
            if (!still_live(c, s, now) || due <= now) {
                *wake = now;
                return true;
            }
            if (due < next) {
                next = due;
            }
            found = true;
        }
    }
    if (found) {
        *wake = next;
    }
    return found;
}

static xlink_status_t set_active(uint64_t* current, bool* active,
                                 uint64_t generation, bool up) {
    if (generation == *current && up == *active) {
        return XLINK_OK;
    }
    if (up ? (*active || generation <= *current) : generation != *current) {
        return XLINK_DENIED;
    }
    *active = up;
    *current = generation;
    return XLINK_OK;
}

xlink_status_t xlink_router_set_link(xlink_router_t* router, uint8_t link,
                                     uint64_t generation, bool up,
                                     uint64_t now) {
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (link >= router->config->link_count) {
        return XLINK_NOT_FOUND;
    }
    xlink_router_link_state_t* state = &router->config->link_states[link];
    if (up && state->up && state->expires_us) {
        return XLINK_DENIED;
    }
    status = set_active(&state->generation, &state->up, generation, up);
    if (status == XLINK_OK) {
        state->expires_us = 0;
        state->service_us = 0;
    }
    return status;
}

xlink_status_t xlink_router_admit_link(xlink_router_t* router, uint8_t link,
                                       uint64_t generation, uint64_t expires,
                                       uint32_t service, uint64_t now) {
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (link >= router->config->link_count) {
        return XLINK_NOT_FOUND;
    }
    if (!service || expires <= now || service >= expires - now) {
        return XLINK_INVALID;
    }
    xlink_router_link_state_t* state = &router->config->link_states[link];
    if (state->up &&
        (state->expires_us != expires || state->service_us != service)) {
        return XLINK_DENIED;
    }
    status = set_active(&state->generation, &state->up, generation, true);
    if (status == XLINK_OK) {
        state->expires_us = expires;
        state->service_us = service;
    }
    return status;
}

xlink_status_t xlink_router_retire_link(xlink_router_t* router, uint8_t link,
                                        uint64_t generation, uint64_t now) {
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (link >= router->config->link_count) {
        return XLINK_NOT_FOUND;
    }
    xlink_router_link_state_t* state = &router->config->link_states[link];
    if (state->up || generation < state->generation) {
        return XLINK_DENIED;
    }
    state->generation = generation;
    return XLINK_OK;
}

xlink_status_t xlink_router_set_node(xlink_router_t* router, uint16_t id,
                                     uint64_t generation, bool active,
                                     uint64_t now) {
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_router_node_t* local = node(router->config, id);
    return local ? set_active(&local->generation, &local->active, generation,
                              active)
                 : XLINK_NOT_FOUND;
}

xlink_status_t xlink_router_stop(xlink_router_t* router, uint64_t now) {
    xlink_status_t status = enter(router, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_router_config_t* c = router->config;
    router->calling = true;
    for (unsigned i = 0; i < c->slot_count; ++i) {
        if (c->slots[i].size) {
            report(c, &c->slots[i], XLINK_CANCELLED);
        }
    }
    *router = (xlink_router_t){0};
    return XLINK_OK;
}
