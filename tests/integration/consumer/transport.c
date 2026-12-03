/**
 * \file            transport.c
 * \brief           Consume the relocated transport library from C11 or C++17
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport_budget.h>
#include <xlink/transport_endpoint.h>
#include <xlink/transport_frame.h>
#include <xlink/transport_leaf.h>
#include <xlink/transport_rx.h>
#include <xlink/transport_tx.h>
#ifdef XLINK_TEST_SOCKETCAN_PORT
#include <xlink/transport_socketcan.h>
#endif

int main(void) {
#ifdef XLINK_TEST_SOCKETCAN_PORT
    uint8_t incoming[XLINK_TRANSPORT_FD_MTU];
    xlink_transport_frame_t received;
    if (xlink_transport_socketcan_read(-1, incoming, &received) !=
        XLINK_INVALID) {
        return 4;
    }
#endif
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
