/**
 * \file            micro.c
 * \brief           Publish the generated Compact Flow through one COPY mailbox
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_config.h"
#include <xlink/codec/compact.h>

#if !defined(XLINK_GENERATED_MICRO)
#error "Select a generated Micro role"
#endif

static volatile uint8_t s_mailbox[XLINK_COMPACT_RECORD_SIZE];
static uint8_t s_attempts;

xlink_status_t example_leaf_copy(void* context,
                                 const xlink_transport_frame_t* frame) {
    (void)context;
    if (frame->can_id != UINT32_C(0x18000123) ||
        frame->size != sizeof(s_mailbox) ||
        frame->flags != XLINK_TRANSPORT_EXTENDED) {
        return XLINK_CORRUPT;
    }
    if (s_attempts++ == 0U) {
        return XLINK_BUSY;
    }
    for (uint8_t i = 0; i < frame->size; ++i) {
        s_mailbox[i] = frame->data[i];
    }
    return XLINK_OK;
}

int main(void) {
    const uint8_t payload[XLINK_COMPACT_PAYLOAD_SIZE] = {0x85, 0xff, 0x2d, 0};
    const uint8_t expected[XLINK_COMPACT_RECORD_SIZE] = {4,    3,    2,    1,
                                                         0x85, 0xff, 0x2d, 0};
    xlink_can_compact_message_t sample = {.source_generation = 8U,
                                          .target_generation = 11U,
                                          .sequence = UINT32_C(0x01020304),
                                          .data = payload,
                                          .size = sizeof(payload)};
    if (xlink_transport_compact_publish(&xlink_generated_publisher, &sample) !=
        XLINK_DENIED) {
        return 1;
    }
    sample.source_generation = 9U;
    if (xlink_transport_compact_publish(&xlink_generated_publisher, &sample) !=
            XLINK_BUSY ||
        xlink_transport_compact_publish(&xlink_generated_publisher, &sample) !=
            XLINK_OK ||
        s_attempts != 2U) {
        return 2;
    }
    for (uint8_t i = 0; i < sizeof(s_mailbox); ++i) {
        if (s_mailbox[i] != expected[i]) {
            return 3;
        }
    }
    return 0;
}
