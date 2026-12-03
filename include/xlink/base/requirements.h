/**
 * \file            requirements.h
 * \brief           Requirements for a statically admitted remote Flow
 * \author          X-Gen Lab
 */
#ifndef XLINK_BASE_REQUIREMENTS_H
#define XLINK_BASE_REQUIREMENTS_H

/** \brief Capabilities required by a deployment. Clear representations need
 * explicit trust in the publisher, link and mapping at both endpoints. */
typedef enum {
    XLINK_TRANSPORT_TRUSTED_LINK = 1U,
    XLINK_TRANSPORT_REQUIRE_AUTH = 2U,
    XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK = 4U
} xlink_transport_policy_t;

#endif /* XLINK_BASE_REQUIREMENTS_H */
