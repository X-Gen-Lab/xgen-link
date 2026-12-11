/**
 * \file            identity.h
 * \brief           Scoped execution domain identity
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_IDENTITY_H
#define XLINK_FABRIC_IDENTITY_H

#include <stdint.h>

/** \brief One execution domain instance. Device and domain IDs are
 * provisioned and nonzero. The device provider issues boot_incarnation.
 * The domain owner issues generation within that boot.
 */
typedef struct {
    uint64_t boot_incarnation;
    uint64_t generation;
    uint32_t device_id;
    uint32_t domain_id;
} xlink_fabric_domain_identity_t;

#endif /* XLINK_FABRIC_IDENTITY_H */
