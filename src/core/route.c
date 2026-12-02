/**
 * \file            route.c
 * \brief           Static and leased next-hop selection
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "runtime_internal.h"

const xlink_interface_t*
xlink_route_interface(const xlink_interface_t* interfaces, size_t count,
                      uint8_t id) {
    for (size_t i = 0; i < count; ++i) {
        if (interfaces[i].id == id) {
            return &interfaces[i];
        }
    }
    return NULL;
}

bool xlink_route_up(const xlink_runtime_t* runtime, uint8_t id) {
    const xlink_interface_t* iface = xlink_route_interface(
        runtime->interfaces, runtime->interface_count, id);
    return iface != NULL && runtime->interface_up[iface - runtime->interfaces];
}

xlink_status_t xlink_runtime_interface_set_up(xlink_runtime_t* runtime,
                                              uint8_t interface_id, bool up) {
    if (runtime == NULL || !runtime->live) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
    const xlink_interface_t* iface = xlink_route_interface(
        runtime->interfaces, runtime->interface_count, interface_id);
    if (iface == NULL) {
        return XLINK_NOT_FOUND;
    }
    runtime->interface_up[iface - runtime->interfaces] = up;
    return XLINK_OK;
}

bool xlink_route_valid(const xlink_route_t* route,
                       const xlink_interface_t* interfaces, size_t count) {
    if ((route->first == 0U && route->last != 0U) ||
        route->first > route->last ||
        (route->last > XLINK_UNICAST_MAX && route->first != route->last)) {
        return false;
    }
    return xlink_route_interface(interfaces, count, route->interface_id) !=
           NULL;
}

/** \brief           Lexicographic order: exact, narrowest interval, default;
 *                   then lowest metric and first declaration for equal paths.
 */
static const xlink_route_t* prefer(const xlink_route_t* old,
                                   const xlink_route_t* candidate,
                                   uint16_t target) {
    if (candidate->first != 0U &&
        (candidate->first > target || candidate->last < target)) {
        return old;
    }
    if (old == NULL) {
        return candidate;
    }
    uint16_t width = candidate->first == 0U
                         ? UINT16_MAX
                         : (uint16_t)(candidate->last - candidate->first);
    uint16_t old_width =
        old->first == 0U ? UINT16_MAX : (uint16_t)(old->last - old->first);
    if (width < old_width ||
        (width == old_width && candidate->metric < old->metric)) {
        return candidate;
    }
    return old;
}

const xlink_route_t* xlink_route_lookup(const xlink_runtime_t* runtime,
                                        uint16_t destination) {
    if (destination == 0U || destination > XLINK_UNICAST_MAX) {
        return NULL;
    }
    const xlink_route_t* best = NULL;
    for (size_t i = 0; i < runtime->route_count; ++i) {
        if (xlink_route_up(runtime, runtime->routes[i].interface_id)) {
            best = prefer(best, &runtime->routes[i], destination);
        }
    }
#if XLINK_HAS_ROUTING
    for (size_t i = 0; i < runtime->learned_capacity; ++i) {
        const xlink_learned_route_t* entry = &runtime->learned[i];
        if (entry->route.first != 0U &&
            !xlink_due(runtime->now_ms, entry->expiry)) {
            if (xlink_route_up(runtime, entry->route.interface_id)) {
                best = prefer(best, &entry->route, destination);
            }
        }
    }
#endif
    return best;
}

xlink_status_t xlink_runtime_learn(xlink_runtime_t* runtime,
                                   const xlink_route_t* route, uint32_t now_ms,
                                   uint32_t lifetime_ms) {
    if (runtime == NULL || !runtime->live || route == NULL ||
        lifetime_ms == 0U || lifetime_ms >= UINT32_C(0x80000000) ||
        route->first == 0U || route->last > XLINK_UNICAST_MAX ||
        !xlink_route_valid(route, runtime->interfaces,
                           runtime->interface_count)) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
#if XLINK_HAS_ROUTING
    xlink_learned_route_t* free_entry = NULL;
    for (size_t i = 0; i < runtime->learned_capacity; ++i) {
        xlink_learned_route_t* entry = &runtime->learned[i];
        if (entry->route.first == route->first &&
            entry->route.last == route->last &&
            entry->route.interface_id == route->interface_id &&
            entry->route.next_hop == route->next_hop) {
            free_entry = entry;
            break;
        }
        if (free_entry == NULL &&
            (entry->route.first == 0U || xlink_due(now_ms, entry->expiry))) {
            free_entry = entry;
        }
    }
    if (free_entry == NULL) {
        return XLINK_NO_SPACE;
    }
    free_entry->route = *route;
    free_entry->expiry = now_ms + lifetime_ms;
    runtime->now_ms = now_ms;
    return XLINK_OK;
#else
    (void)now_ms;
    return XLINK_UNSUPPORTED;
#endif
}

xlink_status_t xlink_runtime_replace_learned(xlink_runtime_t* runtime,
                                             const xlink_route_t* routes,
                                             size_t count, uint32_t now_ms,
                                             uint32_t lifetime_ms) {
    if (runtime == NULL || !runtime->live ||
        (count != 0U && (routes == NULL || lifetime_ms == 0U ||
                         lifetime_ms >= UINT32_C(0x80000000)))) {
        return XLINK_INVALID;
    }
    if (runtime->polling || runtime->protected_call) {
        return XLINK_BUSY;
    }
#if XLINK_HAS_ROUTING
    if (count > runtime->learned_capacity) {
        return XLINK_NO_SPACE;
    }
    for (size_t i = 0; i < count; ++i) {
        const xlink_route_t* route = &routes[i];
        if (route->first == 0U || route->last > XLINK_UNICAST_MAX ||
            !xlink_route_valid(route, runtime->interfaces,
                               runtime->interface_count)) {
            return XLINK_INVALID;
        }
        for (size_t j = 0; j < i; ++j) {
            const xlink_route_t* previous = &routes[j];
            if (route->first == previous->first &&
                route->last == previous->last &&
                route->interface_id == previous->interface_id &&
                route->next_hop == previous->next_hop) {
                return XLINK_INVALID;
            }
        }
    }
    for (size_t i = 0; i < count; ++i) {
        runtime->learned[i] = (xlink_learned_route_t){
            .route = routes[i], .expiry = now_ms + lifetime_ms};
    }
    for (size_t i = count; i < runtime->learned_capacity; ++i) {
        runtime->learned[i].route.first = 0U;
    }
    runtime->now_ms = now_ms;
    return XLINK_OK;
#else
    (void)now_ms;
    return XLINK_UNSUPPORTED;
#endif
}
