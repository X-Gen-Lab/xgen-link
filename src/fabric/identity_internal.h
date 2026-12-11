/**
 * \file            identity_internal.h
 * \brief           Scope checks for Fabric activation identities
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_IDENTITY_INTERNAL_H
#define XLINK_FABRIC_IDENTITY_INTERNAL_H

#include <stdbool.h>
#include <xlink/fabric/identity.h>

static inline bool
xlink_fabric_domain_valid(const xlink_fabric_domain_identity_t* identity) {
    return identity->device_id && identity->domain_id &&
           identity->boot_incarnation && identity->generation;
}

static inline bool
xlink_fabric_same_domain(const xlink_fabric_domain_identity_t* first,
                         const xlink_fabric_domain_identity_t* second) {
    return first->device_id == second->device_id &&
           first->domain_id == second->domain_id;
}

static inline bool
xlink_fabric_same_instance(const xlink_fabric_domain_identity_t* first,
                           const xlink_fabric_domain_identity_t* second) {
    return xlink_fabric_same_domain(first, second) &&
           first->boot_incarnation == second->boot_incarnation &&
           first->generation == second->generation;
}

#endif /* XLINK_FABRIC_IDENTITY_INTERNAL_H */
