/**
 * \file            publisher.c
 * \brief           Publish a fixed sample through a copied mailbox
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/bindings/can/publisher.h>
#if __STDC_HOSTED__ && !defined(__AVR__) && !defined(__MSP430__)
#include <stdio.h>
#endif

typedef struct {
    uint8_t data[8];
    uint8_t offers;
    bool busy;
} mailbox_t;

static xlink_status_t copy(void* context,
                           const xlink_transport_frame_t* frame) {
    mailbox_t* mailbox = context;
    if (frame->can_id != UINT32_C(0x08000123) ||
        frame->flags != XLINK_TRANSPORT_EXTENDED || frame->size != 8) {
        return XLINK_IO;
    }
    ++mailbox->offers;
    if (mailbox->busy) {
        return XLINK_BUSY;
    }
    memcpy(mailbox->data, frame->data, sizeof(mailbox->data));
    mailbox->busy = true;
    return XLINK_OK;
}

int main(void) {
    static mailbox_t mailbox = {.busy = true};
    static const xlink_transport_compact_publisher_t port = {
        .can_id = UINT32_C(0x08000123),
        .source_generation = 7,
        .target_generation = 9,
        .requirements = XLINK_TRANSPORT_TRUSTED_LINK,
        .copy = copy,
        .context = &mailbox,
    };
    /* The owner opens this fixed mapping only after all old frame sources
     * are fenced and the agreed residence interval has elapsed. */
    const xlink_transport_barrier_t proof = {.last_release_us = 20,
                                             .both_closed = true,
                                             .queues_drained = true,
                                             .mapping_confirmed = true};
    if (!xlink_transport_barrier_ready(&proof, 30, 10)) {
        return 1;
    }
    uint8_t payload[] = {0x85, 0xff, 0x2d, 0x00};
    xlink_can_compact_message_t sample = {
        .source_generation = 6,
        .target_generation = 9,
        .sequence = UINT32_C(0x01020304),
        .data = payload,
        .size = sizeof(payload),
    };
    if (xlink_transport_compact_publish(&port, &sample) != XLINK_DENIED ||
        mailbox.offers != 0) {
        return 2;
    }
    sample.source_generation = 7;
    if (xlink_transport_compact_publish(&port, &sample) != XLINK_BUSY ||
        mailbox.offers != 1) {
        return 3;
    }
    mailbox.busy = false;
    if (xlink_transport_compact_publish(&port, &sample) != XLINK_OK ||
        mailbox.offers != 2) {
        return 4;
    }
    memset(payload, 0, sizeof(payload));
    const uint8_t expected[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    if (memcmp(mailbox.data, expected, sizeof(expected)) != 0) {
        return 5;
    }
#if __STDC_HOSTED__ && !defined(__AVR__) && !defined(__MSP430__)
    puts("{\"published\":1,\"busy_offers\":1,\"record_bytes\":8,\"payload_"
         "bytes\":4,\"mailbox_peak_frames\":1}");
#endif
    return 0;
}
