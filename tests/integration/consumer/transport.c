/**
 * \file            transport.c
 * \brief           Consume the relocated transport library from C11 or C++17
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/frame.h>
#include <xlink/transport/budget.h>

int main(void) {
    const uint8_t data[] = {1, 2, 3, 4, 5};
    uint8_t frame[8], size = 0;
    uint16_t next = 0;
    if (xlink_transport_segment_encode(8, 42, data, sizeof(data), 0, frame,
                                       sizeof(frame), &size,
                                       &next) != XLINK_OK) {
        return 1;
    }
    xlink_transport_segment_t part;
    if (xlink_transport_segment_decode(8, frame, size, 0, &part) != XLINK_OK ||
        next != 4 || part.total != sizeof(data) || !part.first || part.last ||
        part.data[3] != 4) {
        return 2;
    }
    const xlink_transport_demand_t job = {160, 10000, 5000, 1};
    const xlink_transport_bounds_t bounds = {160, 0, 1900, 1};
    const xlink_transport_interference_t higher = {160, 20000, 0, 1};
    xlink_transport_response_t proof;
    return xlink_transport_admit(&job, &bounds, &higher, 1, &proof) ==
                       XLINK_OK &&
                   proof.slack_us == 2620
               ? 0
               : 3;
}
