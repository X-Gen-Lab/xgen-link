/**
 * \file            lifecycle.c
 * \brief           Gate a Flow on finite admission and retire its providers
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/fabric/lifecycle.h>

#include "identity_internal.h"

xlink_status_t
xlink_fabric_flow_init(xlink_fabric_flow_t* flow,
                       const xlink_fabric_flow_config_t* config) {
    if (!flow || !config || !config->flow_id || !config->verify ||
        !config->fence || !config->max_observation_age_us) {
        return XLINK_INVALID;
    }
    if (flow->config) {
        return XLINK_BUSY;
    }
    *flow = (xlink_fabric_flow_t){.config = config};
    return XLINK_OK;
}

static bool valid_binding(const xlink_fabric_flow_binding_t* binding) {
    uint8_t zero[XLINK_FABRIC_DEPLOYMENT_DIGEST_SIZE] = {0};
    return binding->revision && binding->activation &&
           binding->source_node_generation && binding->target_node_generation &&
           binding->path_id && binding->path_generation &&
           xlink_fabric_domain_valid(&binding->source) &&
           xlink_fabric_domain_valid(&binding->target) &&
           memcmp(binding->deployment_digest, zero, sizeof(zero)) != 0;
}

static xlink_status_t
validate_evidence(const xlink_fabric_flow_t* flow,
                  const xlink_fabric_flow_evidence_t* evidence,
                  uint64_t now_us) {
    if (!valid_binding(&evidence->binding) || !evidence->observation_id ||
        evidence->observed_us > now_us ||
        evidence->expires_us <= evidence->observed_us) {
        return XLINK_INVALID;
    }

    const xlink_fabric_flow_binding_t* prior = &flow->evidence.binding;
    const xlink_fabric_flow_binding_t* next = &evidence->binding;
    if (next->flow_id != flow->config->flow_id ||
        next->activation <= prior->activation ||
        next->revision < prior->revision ||
        (next->revision == prior->revision &&
         memcmp(next->deployment_digest, prior->deployment_digest,
                XLINK_FABRIC_DEPLOYMENT_DIGEST_SIZE)) ||
        ((flow->config->require_protection || flow->evidence.protected_path) &&
         !evidence->protected_path)) {
        return XLINK_DENIED;
    }
    if (now_us >= evidence->expires_us ||
        now_us - evidence->observed_us > flow->config->max_observation_age_us) {
        return XLINK_TIMEOUT;
    }
    return XLINK_OK;
}

xlink_status_t
xlink_fabric_flow_activate(xlink_fabric_flow_t* flow,
                           const xlink_fabric_flow_evidence_t* evidence,
                           uint64_t now_us) {
    if (!flow || !flow->config || !evidence) {
        return XLINK_INVALID;
    }
    if (flow->calling || flow->phase != XLINK_FABRIC_FLOW_CLOSED) {
        return XLINK_BUSY;
    }
    if (now_us < flow->now_us) {
        return XLINK_INVALID;
    }
    flow->now_us = now_us;
    xlink_status_t status = validate_evidence(flow, evidence, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    flow->calling = true;
    status = flow->config->verify(flow->config->context, evidence, now_us);
    flow->calling = false;
    if (status == XLINK_OK) {
        flow->evidence = *evidence;
        flow->phase = XLINK_FABRIC_FLOW_ACTIVE;
    }
    return status;
}

static xlink_status_t inspect_lease(xlink_fabric_flow_t* flow,
                                    uint64_t now_us) {
    if (now_us < flow->now_us) {
        flow->phase = XLINK_FABRIC_FLOW_QUIESCING;
        return XLINK_INVALID;
    }
    flow->now_us = now_us;
    if (now_us >= flow->evidence.expires_us) {
        flow->phase = XLINK_FABRIC_FLOW_QUIESCING;
        return XLINK_TIMEOUT;
    }
    return XLINK_OK;
}

static bool same_binding(const xlink_fabric_flow_binding_t* first,
                         const xlink_fabric_flow_binding_t* second) {
    return first->flow_id == second->flow_id &&
           first->activation == second->activation &&
           first->revision == second->revision &&
           first->path_id == second->path_id &&
           first->path_generation == second->path_generation &&
           first->source_node_generation == second->source_node_generation &&
           first->target_node_generation == second->target_node_generation &&
           xlink_fabric_same_instance(&first->source, &second->source) &&
           xlink_fabric_same_instance(&first->target, &second->target) &&
           memcmp(first->deployment_digest, second->deployment_digest,
                  XLINK_FABRIC_DEPLOYMENT_DIGEST_SIZE) == 0;
}

xlink_status_t
xlink_fabric_flow_check(xlink_fabric_flow_t* flow,
                        const xlink_fabric_flow_binding_t* binding,
                        uint64_t deadline_us, uint64_t now_us) {
    if (!flow || !flow->config || !binding || !deadline_us) {
        return XLINK_INVALID;
    }
    if (flow->calling) {
        return XLINK_BUSY;
    }
    if (flow->phase != XLINK_FABRIC_FLOW_ACTIVE ||
        !same_binding(binding, &flow->evidence.binding)) {
        return XLINK_DENIED;
    }
    xlink_status_t status = inspect_lease(flow, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    return now_us < deadline_us ? XLINK_OK : XLINK_TIMEOUT;
}

xlink_status_t
xlink_fabric_flow_withdraw(xlink_fabric_flow_t* flow,
                           const xlink_fabric_flow_binding_t* binding) {
    if (!flow || !flow->config || !binding || !binding->activation) {
        return XLINK_INVALID;
    }
    if (flow->calling) {
        return XLINK_BUSY;
    }
    if (!same_binding(binding, &flow->evidence.binding)) {
        return XLINK_DENIED;
    }
    if (flow->phase == XLINK_FABRIC_FLOW_ACTIVE) {
        flow->phase = XLINK_FABRIC_FLOW_QUIESCING;
    }
    return XLINK_OK;
}

static xlink_fabric_flow_phase_fn
phase_operation(const xlink_fabric_flow_config_t* config,
                xlink_fabric_flow_phase_t phase) {
    switch (phase) {
        case XLINK_FABRIC_FLOW_QUIESCING:
            return config->quiesce;
        case XLINK_FABRIC_FLOW_DRAINING:
            return config->drain;
        case XLINK_FABRIC_FLOW_FENCING:
            return config->fence;
        case XLINK_FABRIC_FLOW_RELEASING:
            return config->release;
        default:
            return NULL;
    }
}

static void advance(xlink_fabric_flow_t* flow) {
    if (flow->phase == XLINK_FABRIC_FLOW_RELEASING) {
        flow->phase = XLINK_FABRIC_FLOW_CLOSED;
    } else {
        ++flow->phase;
    }
}

xlink_status_t xlink_fabric_flow_step(xlink_fabric_flow_t* flow,
                                      uint64_t now_us) {
    if (!flow || !flow->config) {
        return XLINK_INVALID;
    }
    if (flow->calling) {
        return XLINK_BUSY;
    }
    if (flow->phase == XLINK_FABRIC_FLOW_ACTIVE) {
        xlink_status_t status = inspect_lease(flow, now_us);
        if (status == XLINK_OK) {
            return XLINK_NOT_FOUND;
        }
    } else if (now_us > flow->now_us) {
        flow->now_us = now_us;
    }
    bool called = false;
    while (flow->phase != XLINK_FABRIC_FLOW_CLOSED) {
        xlink_fabric_flow_phase_fn operation =
            phase_operation(flow->config, flow->phase);
        if (operation) {
            if (called) {
                return XLINK_BUSY;
            }
            flow->calling = true;
            xlink_status_t status =
                operation(flow->config->context, &flow->evidence.binding);
            flow->calling = false;
            if (status != XLINK_OK) {
                return status;
            }
            called = true;
        }
        advance(flow);
    }
    return XLINK_OK;
}

xlink_status_t xlink_fabric_flow_state(const xlink_fabric_flow_t* flow,
                                       xlink_fabric_flow_phase_t* phase,
                                       uint64_t* activation,
                                       uint64_t* wake_us) {
    if (!flow || !flow->config || !phase || !activation || !wake_us) {
        return XLINK_INVALID;
    }
    *phase = flow->phase;
    *activation = flow->evidence.binding.activation;
    *wake_us = flow->phase == XLINK_FABRIC_FLOW_ACTIVE
                   ? flow->evidence.expires_us
                   : UINT64_MAX;
    return XLINK_OK;
}
