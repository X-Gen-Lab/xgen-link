/**
 * \file            endpoint.c
 * \brief           Consume the endpoint bridge from standalone C or C++
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/bindings/can/publisher.h>
#include <xlink/runtime/endpoint.h>

static xlink_status_t copy(void* context,
                           const xlink_transport_frame_t* frame) {
    const uint8_t expected[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    if (frame->size != sizeof(expected) ||
        memcmp(frame->data, expected, sizeof(expected))) {
        return XLINK_INVALID;
    }
    ++*(unsigned*)context;
    return XLINK_OK;
}

int main(void) {
    static xlink_transport_endpoint_t endpoint;
    if (xlink_transport_endpoint_init(&endpoint, NULL, 0, NULL, 0) !=
        XLINK_INVALID) {
        return 1;
    }
    static xlink_transport_compact_publisher_t port;
    static xlink_kernel_message_t sample;
    unsigned copies = 0;
    const uint8_t payload[] = {0x85, 0xff, 0x2d, 0};
    port.can_id = 0x123;
    port.source_generation = 7;
    port.target_generation = 9;
    port.requirements = XLINK_TRANSPORT_TRUSTED_LINK;
    port.copy = copy;
    port.context = &copies;
    sample.source_generation = 7;
    sample.target_generation = 9;
    sample.sequence = UINT32_C(0x01020304);
    sample.data = payload;
    sample.size = sizeof(payload);
    return xlink_transport_compact_publish(&port, &sample) == XLINK_OK &&
                   copies == 1
               ? 0
               : 2;
}
