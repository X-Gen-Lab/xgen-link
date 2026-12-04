/**
 * \file            topology.h
 * \brief           Static addresses and link limits of the reference robot
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_ROBOT_TOPOLOGY_H
#define XLINK_ROBOT_TOPOLOGY_H

#include <stdint.h>

#define ROBOT_COMPACT_CAN_ID UINT32_C(0x08000123)

enum {
    ROBOT_DOMAIN = 1,
    ROBOT_LEAF_NODE = 0x0101,
    ROBOT_LEAF_ENDPOINT = 0x40,
    ROBOT_LEAF_GENERATION = 7,
    ROBOT_CONTROLLER_NODE = 0x0102,
    ROBOT_CONTROLLER_ENDPOINT = 0x41,
    ROBOT_CONTROLLER_GENERATION = 9,
    ROBOT_HOST_NODE = 0x0201,
    ROBOT_HOST_ENDPOINT = 0x51,
    ROBOT_HOST_GENERATION = 11,
    ROBOT_CONFIG_NODE = 0x0103,
    ROBOT_CONFIG_ENDPOINT = 0x61,
    ROBOT_CONFIG_GENERATION = 13,
    /* Maximum source-copy to peer-ingress residence in the shared model. */
    ROBOT_RPC_LEG_US = 9000,
    /* The logical endpoint executor consumes its staged copy at this offset. */
    ROBOT_RPC_HANDOFF_SLOT_US = 8500,
    ROBOT_HOST_HANDOFF_US = 400,
    ROBOT_RECORD_CAPACITY = 96
};

#endif /* XLINK_ROBOT_TOPOLOGY_H */
