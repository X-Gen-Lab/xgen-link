/**
 * \file            lease.c
 * \brief           Check exclusive RPC leases at the staged peer handoff
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../../../../examples/robot/config/config.h"
#include <string.h>

static bool refused(uint32_t deadline_us) {
    robot_config_wire_t wire;
    uint8_t prior[sizeof(wire.bytes)];
    memset(prior, 0x5a, sizeof(prior));
    memcpy(wire.bytes, prior, sizeof(prior));
    /* M4 clamps its copy lease to the pending operation's expiry. */
    return !robot_config_request(1, deadline_us, &wire) && wire.size == 0 &&
           memcmp(wire.bytes, prior, sizeof(prior)) == 0;
}

int main(void) {
    robot_config_wire_t wire;
    return robot_config_request(1, ROBOT_RPC_HANDOFF_SLOT_US + 1U, &wire) &&
                   wire.size != 0 && refused(ROBOT_RPC_HANDOFF_SLOT_US) &&
                   refused(ROBOT_RPC_HANDOFF_SLOT_US - 1U)
               ? 0
               : 1;
}
