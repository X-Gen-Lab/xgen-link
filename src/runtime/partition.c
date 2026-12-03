/**
 * \file            partition.c
 * \brief           Static logical address ownership across local executors
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/runtime/kernel.h>

static bool valid_manifest(const xlink_kernel_config_t* config) {
    if (!config || !config->domain || config->peer_count > config->node_count ||
        (config->node_count && !config->nodes) ||
        (config->flow_count && (!config->flows || !config->slots))) {
        return false;
    }
    for (unsigned i = 0; i < config->node_count; ++i) {
        if (!config->nodes[i].id) {
            return false;
        }
    }
    return true;
}

static bool already_claimed(const xlink_kernel_config_t* const* configs,
                            size_t owner, unsigned node) {
    const xlink_kernel_config_t* current = configs[owner];
    uint16_t id = current->nodes[node].id;
    for (size_t i = 0; i <= owner; ++i) {
        const xlink_kernel_config_t* previous = configs[i];
        if (previous->domain != current->domain ||
            (i != owner &&
             node >= (unsigned)(current->node_count - current->peer_count))) {
            continue;
        }
        /* Peer references can appear in many manifests, but all identities
         * within a single manifest must be distinct. */
        unsigned end =
            i == owner
                ? node
                : (unsigned)(previous->node_count - previous->peer_count);
        for (unsigned j = 0; j < end; ++j) {
            if (previous->nodes[j].id == id) {
                return true;
            }
        }
    }
    return false;
}

xlink_status_t
xlink_kernel_check_partition(const xlink_kernel_config_t* const* configs,
                             size_t count) {
    if ((count && !configs) || count > SIZE_MAX / sizeof(*configs)) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!valid_manifest(configs[i])) {
            return XLINK_INVALID;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        for (unsigned node = 0; node < configs[i]->node_count; ++node) {
            if (already_claimed(configs, i, node)) {
                return XLINK_DUPLICATE;
            }
        }
    }
    return XLINK_OK;
}
