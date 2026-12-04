/**
 * \file            rtos.c
 * \brief           Check the reference controller's adopted value on an RTOS
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "rtos.h"

const robot_rtos_event_t robot_rtos_inputs[ROBOT_RTOS_INPUTS] = {
    {1},
    {2},
#ifdef XLINK_DEMO_ROBOT
    {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0},
#endif
};

#ifdef XLINK_DEMO_ROBOT
#include "controller/controller.h"
#include "topology.h"
#include <string.h>
#include <xlink/codec/canonical.h>

bool robot_rtos_controller(const uint8_t input[XLINK_COMPACT_RECORD_SIZE]) {
    static const uint8_t expected[] = {0x9c, 0xff, 0x2d, 0};
    uint8_t wire[ROBOT_RECORD_CAPACITY];
    xlink_canonical_record_t report;
    size_t size;
    return robot_controller_run(input, XLINK_COMPACT_RECORD_SIZE, wire,
                                sizeof(wire), &size) == XLINK_OK &&
           size == 51 &&
           xlink_canonical_decode(wire, size, &report) == XLINK_OK &&
           report.kind == XLINK_CANONICAL_SAMPLE &&
           report.domain == ROBOT_DOMAIN &&
           report.source == ROBOT_CONTROLLER_NODE &&
           report.source_endpoint == ROBOT_CONTROLLER_ENDPOINT &&
           report.source_generation == ROBOT_CONTROLLER_GENERATION &&
           report.destination == ROBOT_HOST_NODE &&
           report.destination_endpoint == ROBOT_HOST_ENDPOINT &&
           report.target_generation == ROBOT_HOST_GENERATION &&
           report.identity.sequence == UINT32_C(0x01020304) &&
           report.payload_size == sizeof(expected) &&
           memcmp(report.payload, expected, sizeof(expected)) == 0;
}
#endif
