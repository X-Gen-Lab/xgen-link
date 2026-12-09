/**
 * \file            failover.c
 * \brief           Static path probing, readmission and last-access retirement
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/network/failover.h>

#include "router_internal.h"

static const xlink_router_link_state_t* binding(const xlink_path_t* path) {
    return &path->declaration->link_states[path->config->link];
}

static xlink_status_t enter(xlink_path_t* path, uint64_t now) {
    if (!path || !path->config) {
        return XLINK_INVALID;
    }
    xlink_router_t* router = path->config->router;
    if (path->calling || router->calling) {
        return XLINK_BUSY;
    }
    if (router->config != path->declaration || now < path->now_us ||
        now < router->now_us) {
        return XLINK_INVALID;
    }
    path->now_us = now;
    router->now_us = now;
    return XLINK_OK;
}

static xlink_status_t evidence_status(const xlink_path_t* path,
                                      const xlink_path_evidence_t* e,
                                      uint64_t now) {
    if (!e || !e->observation_id || !e->service_us || e->observed_us > now ||
        e->generation != path->generation ||
        e->max_record <
            path->declaration->links[path->config->link].max_record) {
        return XLINK_DENIED;
    }
    if (now - e->observed_us >= path->config->max_observation_age_us ||
        e->expires_us <= now || e->service_us >= e->expires_us - now) {
        return XLINK_TIMEOUT;
    }
    return XLINK_OK;
}

static xlink_status_t verify(xlink_path_t* path,
                             const xlink_path_evidence_t* evidence,
                             uint64_t now) {
    xlink_status_t status = evidence_status(path, evidence, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_path_config_t* c = path->config;
    path->calling = true;
    c->router->calling = true;
    status = c->verify(c->context, path->declaration, c->link, evidence, now);
    c->router->calling = false;
    path->calling = false;
    return status;
}

xlink_status_t xlink_path_init(xlink_path_t* path, const xlink_path_config_t* c,
                               uint64_t now) {
    if (!path || !c || !c->router || !c->router->config || !c->verify ||
        !c->drain || !c->max_observation_age_us || now < c->router->now_us ||
        c->link >= c->router->config->link_count) {
        return XLINK_INVALID;
    }
    if (path->calling || path->config || c->router->calling) {
        return XLINK_BUSY;
    }
    const xlink_router_link_state_t* link =
        &c->router->config->link_states[c->link];
    if (!c->router->config->links[c->link].trusted) {
        return XLINK_DENIED;
    }
    *path = (xlink_path_t){.config = c,
                           .declaration = c->router->config,
                           .now_us = now,
                           .generation = link->generation,
                           .phase = link->up ? XLINK_PATH_ACTIVE
                                             : XLINK_PATH_UNAVAILABLE};
    return XLINK_OK;
}

xlink_status_t xlink_path_probe(xlink_path_t* path, uint64_t generation,
                                uint64_t now) {
    xlink_status_t status = enter(path, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_router_link_state_t* link = binding(path);
    if (path->phase != XLINK_PATH_UNAVAILABLE || link->up) {
        return XLINK_BUSY;
    }
    if (generation <= path->generation || generation <= link->generation) {
        return XLINK_DENIED;
    }
    path->phase = XLINK_PATH_PROBING;
    path->generation = generation;
    return XLINK_OK;
}

xlink_status_t xlink_path_admit(xlink_path_t* path,
                                const xlink_path_evidence_t* evidence,
                                uint64_t now) {
    xlink_status_t status = enter(path, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (path->phase != XLINK_PATH_PROBING) {
        return XLINK_DENIED;
    }
    status = verify(path, evidence, now);
    if (status == XLINK_OK) {
        path->evidence = *evidence;
        path->phase = XLINK_PATH_ADMITTED;
    }
    return status;
}

xlink_status_t xlink_path_activate(xlink_path_t* path, uint64_t now) {
    xlink_status_t status = enter(path, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (path->phase != XLINK_PATH_ADMITTED) {
        return XLINK_DENIED;
    }
    const xlink_path_evidence_t* evidence = &path->evidence;
    status = verify(path, evidence, now);
    if (status == XLINK_OK) {
        status = xlink_router_admit_link(
            path->config->router, path->config->link, evidence->generation,
            evidence->expires_us, evidence->service_us, now);
    }
    if (status != XLINK_BUSY) {
        path->phase =
            status == XLINK_OK ? XLINK_PATH_ACTIVE : XLINK_PATH_PROBING;
    }
    return status;
}

xlink_status_t xlink_path_fail(xlink_path_t* path, uint64_t generation,
                               uint64_t now) {
    xlink_status_t status = enter(path, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (generation != path->generation ||
        path->phase == XLINK_PATH_UNAVAILABLE) {
        return XLINK_DENIED;
    }
    if (path->phase == XLINK_PATH_DRAINING ||
        path->phase == XLINK_PATH_DEGRADED) {
        return XLINK_OK;
    }
    if (path->phase == XLINK_PATH_ACTIVE) {
        status = xlink_router_set_link(path->config->router, path->config->link,
                                       generation, false, now);
        if (status != XLINK_OK) {
            return status;
        }
    }
    path->phase = XLINK_PATH_DEGRADED;
    return XLINK_OK;
}

xlink_status_t xlink_path_step(xlink_path_t* path, uint64_t now) {
    xlink_status_t status = enter(path, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_router_link_state_t* link = binding(path);
    if (path->phase == XLINK_PATH_ACTIVE && link->expires_us &&
        now >= link->expires_us) {
        status = xlink_path_fail(path, path->generation, now);
        return status == XLINK_OK ? XLINK_BUSY : status;
    }
    if (path->phase != XLINK_PATH_DEGRADED &&
        path->phase != XLINK_PATH_DRAINING) {
        return XLINK_OK;
    }
    const xlink_path_config_t* c = path->config;
    path->phase = XLINK_PATH_DRAINING;
    path->calling = true;
    c->router->calling = true;
    status = c->drain(c->context, c->link, path->generation, now);
    c->router->calling = false;
    path->calling = false;
    if (status == XLINK_OK) {
        status =
            xlink_router_retire_link(c->router, c->link, path->generation, now);
        if (status == XLINK_OK) {
            path->phase = XLINK_PATH_UNAVAILABLE;
        }
    }
    return status;
}

xlink_status_t xlink_path_state(const xlink_path_t* path,
                                xlink_path_phase_t* phase, uint64_t* generation,
                                uint64_t* wake) {
    if (!path || !path->config || !phase || !generation || !wake ||
        path->config->router->config != path->declaration) {
        return XLINK_INVALID;
    }
    if (path->calling || path->config->router->calling) {
        return XLINK_BUSY;
    }
    uint64_t expires =
        path->phase == XLINK_PATH_ACTIVE ? binding(path)->expires_us : 0;
    *phase = path->phase;
    *generation = path->generation;
    *wake = expires ? expires : UINT64_MAX;
    return XLINK_OK;
}

xlink_status_t xlink_path_deinit(xlink_path_t* path) {
    if (!path || !path->config) {
        return XLINK_INVALID;
    }
    if (path->calling || path->config->router->calling ||
        path->phase != XLINK_PATH_UNAVAILABLE) {
        return XLINK_BUSY;
    }
    *path = (xlink_path_t){0};
    return XLINK_OK;
}
