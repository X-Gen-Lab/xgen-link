/**
 * \file            topology.c
 * \brief           Leased authenticated link-state snapshots and route planning
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink/topology.h"

#include "../codec/bytes.h"
#include <string.h>

#define SNAPSHOT_VERSION 1U
#define SNAPSHOT_HEADER  10U
#define SNAPSHOT_EDGE    4U
#define NO_LINK          UINT16_MAX

typedef struct {
    uint32_t revision;
    uint32_t expiry;
    uint32_t distance;
    uint32_t from_root;
    uint32_t primary_cost;
    uint32_t alternate_cost;
    uint16_t primary;
    uint16_t alternate;
    uint8_t count;
    bool active;
    bool settled;
} vertex_t;

typedef struct {
    uint16_t target;
    bool up;
} local_link_t;

struct xlink_topology {
    xlink_topology_config_t config;
    vertex_t* vertices;
    xlink_adjacency_t* edges;
    local_link_t* local_links;
    xlink_route_t* staged;
    uint32_t next;
    uint16_t root;
    bool dirty;
    bool scheduled;
};

/** \brief           Allow only provisionable node identities in graph
 * membership. */
static bool unicast(uint16_t id) {
    return id != 0U && id <= XLINK_UNICAST_MAX;
}

/** \brief           Compare wrapping millisecond deadlines inside the
 * half-range horizon. */
static bool due(uint32_t now, uint32_t when) {
    return now - when < UINT32_C(0x80000000);
}

/** \brief           Look up immutable, sorted origin IDs without allocating a
 * map. */
static uint16_t origin_index(const xlink_topology_config_t* config,
                             uint16_t id) {
    size_t lo = 0, hi = config->origin_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2U;
        if (config->origins[mid].node < id) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    if (lo == config->origin_count || config->origins[lo].node != id) {
        return NO_LINK;
    }
    return (uint16_t)lo;
}

/** \brief           Validate graph identities and direct egresses before
 * measuring storage. */
static xlink_status_t validate_config(const xlink_topology_config_t* cfg) {
    if (cfg == NULL || cfg->origins == NULL || cfg->origin_count == 0U ||
        cfg->origin_count > XLINK_UNICAST_MAX || cfg->max_neighbors == 0U ||
        cfg->link_count > UINT16_MAX ||
        (cfg->link_count != 0U && cfg->links == NULL) ||
        cfg->max_lease_ms == 0U || cfg->max_lease_ms >= UINT32_C(0x80000000)) {
        return XLINK_INVALID;
    }
    uint16_t previous = 0;
    for (size_t i = 0; i < cfg->origin_count; ++i) {
        const xlink_topology_origin_t* origin = &cfg->origins[i];
        if (!unicast(origin->node) || previous >= origin->node ||
            origin->session == 0U) {
            return XLINK_INVALID;
        }
        previous = origin->node;
    }
    if (origin_index(cfg, cfg->local) == NO_LINK) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < cfg->link_count; ++i) {
        const xlink_topology_link_t* link = &cfg->links[i];
        if (origin_index(cfg, link->neighbor) == NO_LINK ||
            link->neighbor == cfg->local || link->cost == 0U ||
            link->interface_id == XLINK_LOCAL_INTERFACE) {
            return XLINK_INVALID;
        }
    }
    return XLINK_OK;
}

typedef struct {
    size_t offset;
    uint8_t* base;
    bool ok;
} arena_t;

/** \brief           The size pass and placement pass use the same checked
 * arithmetic. */
static void* reserve(arena_t* a, size_t n, size_t stride, size_t align) {
    size_t pad = (align - (a->offset % align)) % align;
    if (!a->ok || pad > SIZE_MAX - a->offset) {
        a->ok = false;
        return NULL;
    }
    size_t at = a->offset + pad;
    if (n > (SIZE_MAX - at) / stride) {
        a->ok = false;
        return NULL;
    }
    a->offset = at + n * stride;
    return a->base == NULL ? NULL : a->base + at;
}

/** \brief           Reserve separate source rows, shortest-path scratch and
 * publication slots. */
static size_t place(const xlink_topology_config_t* cfg, uint8_t* base) {
    if (cfg->origin_count > SIZE_MAX / cfg->max_neighbors) {
        return 0U;
    }
    arena_t arena = {.base = base, .ok = true};
    xlink_topology_t* g =
        reserve(&arena, 1U, sizeof(*g), _Alignof(xlink_topology_t));
    vertex_t* nodes =
        reserve(&arena, cfg->origin_count, sizeof(*nodes), _Alignof(vertex_t));
    xlink_adjacency_t* edges =
        reserve(&arena, cfg->origin_count * cfg->max_neighbors, sizeof(*edges),
                _Alignof(xlink_adjacency_t));
    local_link_t* links = reserve(&arena, cfg->link_count, sizeof(*links),
                                  _Alignof(local_link_t));
    xlink_route_t* staged = reserve(&arena, 2U * (cfg->origin_count - 1U),
                                    sizeof(*staged), _Alignof(xlink_route_t));
    if (arena.ok && g != NULL) {
        g->config = *cfg;
        g->vertices = nodes;
        g->edges = edges;
        g->local_links = links;
        g->staged = staged;
        g->root = origin_index(cfg, cfg->local);
        g->dirty = true;
        for (size_t i = 0; i < cfg->link_count; ++i) {
            links[i].target = origin_index(cfg, cfg->links[i].neighbor);
            links[i].up = true;
        }
    }
    return arena.ok ? arena.offset : 0U;
}

xlink_status_t
xlink_topology_requirements(const xlink_topology_config_t* config,
                            size_t* bytes, size_t* alignment) {
    if (bytes == NULL || alignment == NULL || bytes == alignment) {
        return XLINK_INVALID;
    }
    xlink_status_t status = validate_config(config);
    if (status != XLINK_OK) {
        return status;
    }
    size_t needed = place(config, NULL);
    if (needed == 0U) {
        return XLINK_NO_SPACE;
    }

    union graph_alignment {
        xlink_topology_t graph;
        vertex_t origin;
        xlink_adjacency_t edge;
        local_link_t link;
        xlink_route_t route;
    };

    *bytes = needed;
    *alignment = _Alignof(union graph_alignment);
    return XLINK_OK;
}

xlink_status_t xlink_topology_init(const xlink_topology_config_t* config,
                                   void* storage, size_t bytes,
                                   xlink_topology_t** topology) {
    if (storage == NULL || topology == NULL) {
        return XLINK_INVALID;
    }
    size_t required, alignment;
    xlink_status_t status =
        xlink_topology_requirements(config, &required, &alignment);
    if (status != XLINK_OK) {
        return status;
    }
    if ((uintptr_t)storage % alignment != 0U) {
        return XLINK_INVALID;
    }
    if (bytes < required) {
        return XLINK_NO_SPACE;
    }
    memset(storage, 0, required);
    (void)place(config, storage);
    *topology = storage;
    return XLINK_OK;
}

xlink_status_t xlink_topology_encode(uint32_t revision, uint32_t lease_ms,
                                     const xlink_adjacency_t* neighbors,
                                     size_t count, uint8_t* output,
                                     size_t capacity, size_t* written) {
    if (revision == 0U || lease_ms >= UINT32_C(0x80000000) ||
        count > UINT8_MAX ||
        (count != 0U && (neighbors == NULL || lease_ms == 0U)) ||
        output == NULL || written == NULL) {
        return XLINK_INVALID;
    }
    size_t length = SNAPSHOT_HEADER + count * SNAPSHOT_EDGE;
    if (length > capacity) {
        return XLINK_NO_SPACE;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!unicast(neighbors[i].node) || neighbors[i].cost == 0U) {
            return XLINK_INVALID;
        }
        for (size_t j = 0; j < i; ++j) {
            if (neighbors[j].node == neighbors[i].node) {
                return XLINK_INVALID;
            }
        }
    }
    output[0] = SNAPSHOT_VERSION;
    output[1] = (uint8_t)count;
    xlink_put32(output + 2U, revision);
    xlink_put32(output + 6U, lease_ms);
    for (size_t i = 0; i < count; ++i) {
        uint8_t* edge = output + SNAPSHOT_HEADER + i * SNAPSHOT_EDGE;
        xlink_put16(edge, neighbors[i].node);
        xlink_put16(edge + 2U, neighbors[i].cost);
    }
    *written = length;
    return XLINK_OK;
}

xlink_status_t xlink_topology_observe(void* context, const xlink_msg_t* m,
                                      uint32_t now_ms) {
    xlink_topology_t* g = context;
    if (g == NULL || m == NULL) {
        return XLINK_INVALID;
    }
    if (m->type != XLINK_EVENT || m->port != XLINK_PORT_TOPOLOGY ||
        (m->flags & XLINK_F_SECURE) == 0U ||
        m->destination != g->config.local || m->source == g->config.local) {
        return XLINK_DENIED;
    }
    uint16_t source = origin_index(&g->config, m->source);
    if (source == NO_LINK || m->session != g->config.origins[source].session) {
        return XLINK_DENIED;
    }
    if (m->payload == NULL || m->payload_len < SNAPSHOT_HEADER) {
        return XLINK_INVALID;
    }
    const uint8_t* data = m->payload;
    if (data[0] != SNAPSHOT_VERSION) {
        return XLINK_UNSUPPORTED;
    }
    const size_t count = data[1];
    const uint32_t revision = xlink_get32(data + 2U);
    const uint32_t lease = xlink_get32(data + 6U);
    if (m->payload_len != SNAPSHOT_HEADER + count * SNAPSHOT_EDGE ||
        revision == 0U || lease > g->config.max_lease_ms ||
        (lease == 0U && count != 0U)) {
        return XLINK_INVALID;
    }
    if (count > g->config.max_neighbors) {
        return XLINK_NO_SPACE;
    }
    vertex_t* v = &g->vertices[source];
    if (revision <= v->revision) {
        return XLINK_DUPLICATE;
    }
    /* Validate the complete row before advancing either its version or lease.
     */
    const uint8_t* list = data + SNAPSHOT_HEADER;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* edge = list + i * SNAPSHOT_EDGE;
        uint16_t id = xlink_get16(edge);
        if (id == m->source || origin_index(&g->config, id) == NO_LINK ||
            xlink_get16(edge + 2U) == 0U) {
            return XLINK_INVALID;
        }
        for (size_t j = 0; j < i; ++j) {
            if (xlink_get16(list + j * SNAPSHOT_EDGE) == id) {
                return XLINK_INVALID;
            }
        }
    }
    xlink_adjacency_t* row =
        g->edges + (size_t)source * g->config.max_neighbors;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* edge = list + i * SNAPSHOT_EDGE;
        row[i].node = origin_index(&g->config, xlink_get16(edge));
        row[i].cost = xlink_get16(edge + 2U);
    }
    v->revision = revision;
    v->count = (uint8_t)count;
    v->expiry = now_ms + lease;
    v->active = lease != 0U;
    g->dirty = true;
    return XLINK_OK;
}

xlink_status_t xlink_topology_set_link(xlink_topology_t* topology, size_t index,
                                       bool up) {
    if (topology == NULL || index >= topology->config.link_count) {
        return XLINK_INVALID;
    }
    if (topology->local_links[index].up != up) {
        topology->local_links[index].up = up;
        topology->dirty = true;
    }
    return XLINK_OK;
}

/** \brief           Distances use positive 16-bit arc costs and at most 32767
 * vertices. */
static void relax(vertex_t* vertices, uint16_t target, uint32_t distance,
                  uint16_t cost) {
    const uint32_t candidate = distance + cost;
    if (candidate < vertices[target].distance) {
        vertices[target].distance = candidate;
    }
}

/** \brief           Run Dijkstra on the local links and the currently leased
 * remote rows. */
static void distances(xlink_topology_t* g, uint16_t start) {
    const size_t n = g->config.origin_count;
    for (size_t i = 0; i < n; ++i) {
        g->vertices[i].distance = UINT32_MAX;
        g->vertices[i].settled = false;
    }
    g->vertices[start].distance = 0U;
    for (;;) {
        uint16_t nearest = NO_LINK;
        uint32_t distance = UINT32_MAX;
        for (size_t i = 0; i < n; ++i) {
            const vertex_t* v = &g->vertices[i];
            if (!v->settled && v->distance < distance) {
                nearest = (uint16_t)i;
                distance = v->distance;
            }
        }
        if (nearest == NO_LINK) {
            return;
        }
        vertex_t* current = &g->vertices[nearest];
        current->settled = true;
        if (nearest == g->root) {
            for (size_t i = 0; i < g->config.link_count; ++i) {
                if (g->local_links[i].up) {
                    relax(g->vertices, g->local_links[i].target, distance,
                          g->config.links[i].cost);
                }
            }
        } else if (current->active) {
            const xlink_adjacency_t* row =
                g->edges + (size_t)nearest * g->config.max_neighbors;
            for (size_t i = 0; i < current->count; ++i) {
                relax(g->vertices, row[i].node, distance, row[i].cost);
            }
        }
    }
}

/** \brief           Break equal-cost ties independently of route declaration
 * order. */
static bool better(const xlink_topology_config_t* cfg, uint16_t candidate,
                   uint32_t cost, uint16_t current, uint32_t current_cost) {
    if (current == NO_LINK || cost != current_cost) {
        return current == NO_LINK || cost < current_cost;
    }
    const xlink_topology_link_t* a = &cfg->links[candidate];
    const xlink_topology_link_t* b = &cfg->links[current];
    if (a->neighbor != b->neighbor) {
        return a->neighbor < b->neighbor;
    }
    if (a->interface_id != b->interface_id) {
        return a->interface_id < b->interface_id;
    }
    return a->next_hop < b->next_hop;
}

/** \brief           Avoid installing identical physical forwarding choices
 * twice. */
static bool same_egress(const xlink_topology_config_t* cfg, uint16_t a,
                        uint16_t b) {
    return b != NO_LINK &&
           cfg->links[a].interface_id == cfg->links[b].interface_id &&
           cfg->links[a].next_hop == cfg->links[b].next_hop;
}

/** \brief           Keep the best two distinct forwarding choices for this
 * destination. */
static void consider(const xlink_topology_config_t* cfg, vertex_t* v,
                     uint16_t link, uint32_t cost) {
    if (better(cfg, link, cost, v->primary, v->primary_cost)) {
        if (!same_egress(cfg, link, v->primary)) {
            v->alternate = v->primary;
            v->alternate_cost = v->primary_cost;
        }
        v->primary = link;
        v->primary_cost = cost;
    } else if (!same_egress(cfg, link, v->primary) &&
               better(cfg, link, cost, v->alternate, v->alternate_cost)) {
        v->alternate = link;
        v->alternate_cost = cost;
    }
}

/** \brief           Evaluate direct neighbors and prepare a complete table
 * before publication. */
static size_t build_routes(xlink_topology_t* g) {
    distances(g, g->root);
    const size_t n = g->config.origin_count;
    for (size_t v = 0; v < n; ++v) {
        vertex_t* vertex = &g->vertices[v];
        vertex->from_root = vertex->distance;
        vertex->primary = NO_LINK;
        vertex->alternate = NO_LINK;
    }
    for (size_t i = 0; i < g->config.link_count; ++i) {
        if (!g->local_links[i].up) {
            continue;
        }
        distances(g, g->local_links[i].target);
        const uint32_t back = g->vertices[g->root].distance;
        for (size_t j = 0; j < n; ++j) {
            vertex_t* v = &g->vertices[j];
            if (j == g->root || v->distance == UINT32_MAX ||
                v->from_root == UINT32_MAX) {
                continue;
            }
            /* RFC 5286 loop-free condition for this immediate neighbor. The
             * sum of two finite simple-path costs fits in uint32_t. */
            if (back != UINT32_MAX && v->distance >= back + v->from_root) {
                continue;
            }
            consider(&g->config, v, (uint16_t)i,
                     v->distance + g->config.links[i].cost);
        }
    }
    size_t count = 0;
    for (size_t j = 0; j < n; ++j) {
        const vertex_t* v = &g->vertices[j];
        const uint16_t choices[] = {v->primary, v->alternate};
        for (size_t rank = 0; rank < 2U && choices[rank] != NO_LINK; ++rank) {
            const xlink_topology_link_t* link = &g->config.links[choices[rank]];
            uint16_t dest = g->config.origins[j].node;
            g->staged[count++] =
                (xlink_route_t){.first = dest,
                                .last = dest,
                                .metric = (uint8_t)rank,
                                .interface_id = link->interface_id,
                                .next_hop = link->next_hop};
        }
    }
    return count;
}

xlink_status_t xlink_topology_apply(xlink_topology_t* g,
                                    xlink_runtime_t* runtime, uint32_t now_ms) {
    if (g == NULL || runtime == NULL) {
        return XLINK_INVALID;
    }
    bool active = false;
    uint32_t lifetime = g->config.max_lease_ms;
    for (size_t i = 0; i < g->config.origin_count; ++i) {
        vertex_t* v = &g->vertices[i];
        if (!v->active) {
            continue;
        }
        if (due(now_ms, v->expiry)) {
            v->active = false;
        } else {
            uint32_t remaining = v->expiry - now_ms;
            if (remaining < lifetime) {
                lifetime = remaining;
            }
            active = true;
        }
    }
    size_t count = build_routes(g);
    xlink_status_t status = xlink_runtime_replace_learned(
        runtime, g->staged, count, now_ms, lifetime);
    if (status != XLINK_OK) {
        g->dirty = true;
        return status;
    }
    g->next = now_ms + lifetime;
    g->scheduled = count != 0U || active;
    g->dirty = false;
    return XLINK_OK;
}

bool xlink_topology_deadline(const xlink_topology_t* topology, uint32_t now_ms,
                             uint32_t* delay_ms) {
    if (topology == NULL || delay_ms == NULL ||
        (!topology->dirty && !topology->scheduled)) {
        return false;
    }
    *delay_ms = topology->dirty || due(now_ms, topology->next)
                    ? 0U
                    : topology->next - now_ms;
    return true;
}
