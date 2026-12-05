/**
 * \file            transport_vectors.c
 * \brief           Exchange raw hop records and length-prefixed CAN data
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "transport_peer.h"
#include <stdio.h>
#include <string.h>
#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>

enum { ID = 0x10000001, TRANSFER = 42 };

static xlink_transport_offer_t write_frame(void* context,
                                           const xlink_transport_frame_t* frame,
                                           xlink_transport_ticket_t ticket) {
    (void)context;
    (void)ticket;
    if (frame->can_id != ID || fputc(frame->size, stdout) == EOF ||
        fwrite(frame->data, 1, frame->size, stdout) != frame->size) {
        return XLINK_TRANSPORT_FAILED;
    }
    return XLINK_TRANSPORT_COPIED;
}

static uint64_t frozen_clock(void* context) {
    (void)context;
    return 0;
}

static void release_record(void* context, xlink_status_t status) {
    xlink_status_t* result = context;
    *result = status;
}

static int encode(uint8_t mtu) {
    static uint8_t record[UINT16_MAX];
    size_t size = fread(record, 1, sizeof(record), stdin);
    if (!size || fgetc(stdin) != EOF || ferror(stdin)) {
        return 1;
    }
    uint8_t data[64];
    xlink_transport_tx_t tx = {0};
    xlink_transport_tx_slot_t slot = {0};
    const xlink_transport_tx_lane_t lane = {
        .can_id = ID,
        .generation = 1,
        .mode = mtu == 8 ? XLINK_TRANSPORT_SEGMENT_CLASSIC
                         : XLINK_TRANSPORT_SEGMENT_FD,
        .first_transfer_id = TRANSFER,
        .max_record = UINT16_MAX,
        .max_lifetime_us = 1,
        .period_us = 1,
        .burst = 1};
    const xlink_transport_tx_config_t config = {.lanes = &lane,
                                                .slots = &slot,
                                                .count = 1,
                                                .max_active = 1,
                                                .frame_data = data,
                                                .frame_capacity = sizeof(data),
                                                .now = frozen_clock,
                                                .offer = write_frame};
    xlink_status_t result = XLINK_BUSY;
    const xlink_transport_tx_record_t item = {.data = record,
                                              .size = (uint16_t)size,
                                              .deadline_us = 1,
                                              .ownership =
                                                  XLINK_TRANSPORT_BORROW,
                                              .release = release_record,
                                              .context = &result};
    size_t worked;
    if (xlink_transport_tx_init(&tx, &config) != XLINK_OK ||
        xlink_transport_tx_submit(&tx, 0, 1, &item) != XLINK_OK ||
        xlink_transport_tx_step(&tx, SIZE_MAX, &worked) != XLINK_OK ||
        !worked || result != XLINK_OK ||
        xlink_transport_tx_stop(&tx, 0, 1) != XLINK_OK ||
        xlink_transport_tx_deinit(&tx) != XLINK_OK) {
        return 2;
    }
    return fflush(stdout) == 0 ? 0 : 3;
}

static xlink_status_t emit(void* context,
                           const xlink_transport_rx_record_t* record) {
    unsigned* calls = context;
    ++*calls;
    if (*calls != 1 || record->lane->can_id != ID || record->generation != 1) {
        return XLINK_INVALID;
    }
    return fwrite(record->data, 1, record->size, stdout) == record->size
               ? XLINK_OK
               : XLINK_IO;
}

static int receive(uint8_t mtu, const test_schema_t* schema) {
    static uint8_t record[UINT16_MAX];
    unsigned calls = 0;
    xlink_transport_rx_t rx = {0};
    xlink_transport_rx_slot_t slot = {.data = record,
                                      .capacity = sizeof(record)};
    const xlink_transport_rx_lane_t lane = {
        .can_id = ID,
        .mode = mtu == 8 ? XLINK_TRANSPORT_SEGMENT_CLASSIC
                         : XLINK_TRANSPORT_SEGMENT_FD,
        .peer = 17,
        .channel = 3,
        .max_record = sizeof(record),
        .lifetime_us = 20000,
        .silence_us = 21000,
        .burst = 1,
        .window = 1};
    xlink_transport_rx_config_t config = {.lanes = &lane,
                                          .slots = &slot,
                                          .accept = emit,
                                          .context = &calls,
                                          .interface_id = 1,
                                          .lane_count = 1,
                                          .max_active = 1};
    test_peer_t peer = {0};
    uint64_t generation = 1;
    if (schema) {
        if (test_peer_init(&peer, schema, lane.mode, false, NULL) != XLINK_OK) {
            return 1;
        }
        config.lanes = &peer.lane;
        config.interface_id = peer.port.interface_id;
        config.accept = xlink_transport_endpoint_accept;
        config.context = &peer.port;
        generation = peer.map.generation;
    }
    uint32_t id = config.lanes->can_id;
    uint64_t now = config.lanes->residence_us;
    const xlink_transport_barrier_t cold = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    if (xlink_transport_rx_init(&rx, &config) != XLINK_OK ||
        xlink_transport_rx_bind(&rx, id, generation, &cold, now) != XLINK_OK) {
        return 1;
    }
    int size;
    uint8_t data[64];
    while ((size = fgetc(stdin)) != EOF) {
        if (!size || size > mtu ||
            fread(data, 1, (size_t)size, stdin) != (size_t)size) {
            return 2;
        }
        bool consumed = false;
        peer.now = now;
        const xlink_transport_frame_t frame = {
            .can_id = id,
            .data = data,
            .size = (uint8_t)size,
            .flags =
                XLINK_TRANSPORT_EXTENDED | (mtu == 8 ? 0 : XLINK_TRANSPORT_FD)};
        if (xlink_transport_rx_feed(&rx, &frame, now++, &consumed) !=
                XLINK_OK ||
            !consumed) {
            return 3;
        }
    }
    if (schema) {
        size_t worked = 0;
        if (peer.calls ||
            xlink_kernel_step(&peer.kernel, 1, &worked) != XLINK_OK ||
            worked != 1 || peer.calls != 1 || !peer.matched) {
            return 4;
        }
    } else if (calls != 1) {
        return 4;
    }
    if (ferror(stdin) ||
        xlink_transport_rx_close(&rx, id, generation) != XLINK_OK ||
        xlink_transport_rx_deinit(&rx) != XLINK_OK || fflush(stdout) != 0) {
        return 4;
    }
    return 0;
}

int main(int argc, char** argv) {
    if ((argc != 3 && argc != 4) ||
        (strcmp(argv[2], "8") != 0 && strcmp(argv[2], "64") != 0)) {
        return 1;
    }
    uint8_t mtu = strcmp(argv[2], "8") == 0 ? 8 : 64;
    if (argc == 4) {
        if (strcmp(argv[1], "deliver") || strlen(argv[3]) != 1 ||
            argv[3][0] < '0' || argv[3][0] > '5') {
            return 1;
        }
        return receive(mtu, &test_schemas[argv[3][0] - '0']);
    }
    if (strcmp(argv[1], "tx") == 0) {
        return encode(mtu);
    }
    return strcmp(argv[1], "rx") == 0 ? receive(mtu, NULL) : 1;
}
