/**
 * \file            main.c
 * \brief           An isolated 8-bit leaf emits one extended Classic CAN sample
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../topology.h"
#include "leaf.h"
#include <string.h>
#if __STDC_HOSTED__
#include "../files.h"
#endif

typedef struct {
    uint8_t frame[XLINK_COMPACT_RECORD_SIZE];
    bool full;
} mailbox_t;

/* The reference CAN controller has one synchronous COPY mailbox. The
 * simulator reads the accepted bytes here after the firmware returns. */
static mailbox_t s_mailbox;

static xlink_status_t copy(void* context,
                           const xlink_transport_frame_t* frame) {
    mailbox_t* box = context;
    if (frame->can_id != ROBOT_COMPACT_CAN_ID ||
        frame->flags != XLINK_TRANSPORT_EXTENDED ||
        frame->size != sizeof(box->frame)) {
        return XLINK_IO;
    }
    if (box->full) {
        return XLINK_BUSY;
    }
    memcpy(box->frame, frame->data, sizeof(box->frame));
    box->full = true;
    return XLINK_OK;
}

static int run(void) {
    static const xlink_transport_compact_publisher_t port = {
        .can_id = ROBOT_COMPACT_CAN_ID,
        .source_generation = ROBOT_LEAF_GENERATION,
        .target_generation = ROBOT_CONTROLLER_GENERATION,
        .requirements = XLINK_TRANSPORT_TRUSTED_LINK,
        .copy = copy,
        .context = &s_mailbox,
    };
    static const uint8_t velocities[] = {0x85, 0xff, 0x2d, 0x00};
    static robot_leaf_t leaf = {.port = &port,
                                .sequence = UINT32_C(0x01020304)};
    xlink_transport_barrier_t proof = {
        .last_release_us = 20,
        .both_closed = true,
        .mapping_confirmed = true,
    };
    uint32_t reopen_us = 20 + ROBOT_LEAF_RESIDENCE_US;
    if (robot_leaf_bind(&leaf, &proof, reopen_us) ||
        robot_leaf_publish(&leaf, velocities) != XLINK_DENIED ||
        s_mailbox.full) {
        return 1;
    }
    proof.queues_drained = true;
    if (robot_leaf_bind(&leaf, &proof, reopen_us - 1U) ||
        !robot_leaf_bind(&leaf, &proof, reopen_us)) {
        return 2;
    }
    /* The driver owns an earlier frame until the mailbox becomes available. */
    s_mailbox.full = true;
    if (robot_leaf_publish(&leaf, velocities) != XLINK_BUSY) {
        return 3;
    }
    s_mailbox.full = false;
    if (robot_leaf_publish(&leaf, velocities) != XLINK_OK || !s_mailbox.full) {
        return 4;
    }
    /* A subsequent loss of isolation closes the producer immediately. */
    if (robot_leaf_bind(&leaf, NULL, reopen_us) ||
        robot_leaf_publish(&leaf, velocities) != XLINK_DENIED) {
        return 5;
    }
    return 0;
}

#if __STDC_HOSTED__
int main(int argc, char** argv) {
    if (argc != 2 || run() != 0) {
        return 1;
    }
    return robot_write_file(argv[1], s_mailbox.frame, sizeof(s_mailbox.frame))
               ? 0
               : 1;
}
#else
int main(void) {
    return run();
}
#endif
