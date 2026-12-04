/**
 * \file            config.h
 * \brief           Fixed commissioning service and its reference path budget
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_EXAMPLE_ROBOT_CONFIG_H
#define XLINK_EXAMPLE_ROBOT_CONFIG_H

#include "../topology.h"
#include <stdbool.h>
#include <xlink/messaging/delivery.h>

enum {
    CONFIG_LIMIT_MAX = 2000,
    CONFIG_LIMIT_DEFAULT = 1200,
    CONFIG_VALUE_BYTES = 2,
    CONFIG_HOPS = 2,
    CONFIG_CLASS = 2,
    CONFIG_RETRY_US = 10000,
    CONFIG_RETRY_SPAN_US = 15000,
    CONFIG_RETRY_INGRESS_US = CONFIG_RETRY_US + ROBOT_RPC_HANDOFF_SLOT_US,
    CONFIG_DEADLINE_US = 30000,
    CONFIG_REPLY_US = CONFIG_RETRY_INGRESS_US + ROBOT_RPC_HANDOFF_SLOT_US
};

_Static_assert(
    ROBOT_RPC_HANDOFF_SLOT_US > 0 &&
        ROBOT_RPC_HANDOFF_SLOT_US < ROBOT_RPC_LEG_US &&
        CONFIG_RETRY_US + 2 * ROBOT_RPC_LEG_US < CONFIG_DEADLINE_US,
    "the admitted retry and return paths must fit the operation deadline");

typedef struct {
    uint8_t bytes[ROBOT_RECORD_CAPACITY];
    size_t size;
} robot_config_wire_t;

static inline uint16_t robot_config_value(const uint8_t* bytes) {
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)bytes[1] << 8U);
}

/* The route delivers to a staged peer. Its owner consumes in the agreed
 * handoff slot, strictly inside the expiry supplied by M4. The port sets the
 * hop envelope and borrows the request or response identity. */
static inline xlink_status_t
robot_config_encode(const xlink_canonical_record_t* record,
                    robot_config_wire_t* wire, uint32_t copied_us,
                    uint64_t deadline_us) {
    if ((uint64_t)copied_us + ROBOT_RPC_HANDOFF_SLOT_US >= deadline_us) {
        return XLINK_TIMEOUT;
    }
    xlink_canonical_record_t local = *record;
    local.remaining_hops = CONFIG_HOPS;
    return xlink_canonical_encode(&local, wire->bytes, sizeof(wire->bytes),
                                  &wire->size);
}

/* Input and retry are borrowed separately. On success, output contains the
 * replay generated from the server's retained result. */
bool robot_config_serve(const robot_config_wire_t* input,
                        const robot_config_wire_t* retry,
                        robot_config_wire_t* output);
bool robot_config_request(uint16_t limit, uint32_t deadline_us,
                          robot_config_wire_t* output);
bool robot_config_verify(const robot_config_wire_t* request,
                         const robot_config_wire_t* reply, uint32_t now_us);
bool robot_config_client(uint16_t limit);

#endif /* XLINK_EXAMPLE_ROBOT_CONFIG_H */
