/**
 * \file            can_link.c
 * \brief           Feed production CAN TX frames into production RX
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "can_link.h"

#ifdef XLINK_DEMO_SOCKETCAN
#include <poll.h>
#include <xlink/ports/linux/socketcan.h>
#endif

static uint64_t now(void* context) {
    return *(const uint64_t*)context;
}

static xlink_transport_offer_t offer(void* context,
                                     const xlink_transport_frame_t* frame,
                                     xlink_transport_ticket_t ticket) {
    (void)ticket;
    demo_link_t* link = context;
#ifdef XLINK_DEMO_SOCKETCAN
    uint8_t received[64];
    xlink_transport_frame_t input;
    if (link->source_fd >= 0) {
        xlink_transport_offer_t sent =
            xlink_transport_socketcan_offer(&link->source_fd, frame, ticket);
        if (sent != XLINK_TRANSPORT_COPIED) {
            return sent;
        }
        struct pollfd ready = {.fd = link->target_fd, .events = POLLIN};
        if (poll(&ready, 1, 2000) != 1 ||
            xlink_transport_socketcan_read(link->target_fd, received, &input) !=
                XLINK_OK) {
            link->fault = XLINK_IO;
            return XLINK_TRANSPORT_FAILED;
        }
        frame = &input;
    }
#endif
    bool consumed = false;
    xlink_status_t status =
        xlink_transport_rx_feed(&link->rx, frame, *link->time, &consumed);
    ++link->frames;
    if ((status != XLINK_OK && status != XLINK_DUPLICATE) || !consumed) {
        link->fault = status == XLINK_OK ? XLINK_IO : status;
        return XLINK_TRANSPORT_FAILED;
    }
    return XLINK_TRANSPORT_COPIED;
}

xlink_status_t demo_can_init(demo_link_t* link, uint32_t can_id, uint64_t* time,
                             uint8_t mode, xlink_messaging_accept_fn accept,
                             void* context) {
    link->accept = (xlink_messaging_can_rx_t){.lane = &link->rx_lane,
                                              .accept = accept,
                                              .context = context,
                                              .now = now,
                                              .clock_context = time,
                                              .generation = 1,
                                              .interface_id = 1,
                                              .requirements =
                                                  XLINK_TRANSPORT_TRUSTED_LINK};
    return demo_can_init_raw(link, can_id, 1, time, mode,
                             xlink_messaging_can_accept, &link->accept);
}

xlink_status_t demo_can_init_raw(demo_link_t* link, uint32_t can_id,
                                 uint16_t interface_id, uint64_t* time,
                                 uint8_t mode,
                                 xlink_transport_rx_accept_fn accept,
                                 void* context) {
    link->time = time;
#ifdef XLINK_DEMO_SOCKETCAN
    link->source_fd = -1;
    link->target_fd = -1;
#endif
    link->tx_lane =
        (xlink_transport_tx_lane_t){.can_id = can_id,
                                    .generation = 1,
                                    .max_record = sizeof(link->output),
                                    .max_lifetime_us = 40,
                                    .residence_us = 8,
                                    .period_us = 1,
                                    .burst = 1,
                                    .mode = mode};
    link->rx_lane =
        (xlink_transport_rx_lane_t){.can_id = can_id,
                                    .peer = (uint16_t)can_id,
                                    .channel = 1,
                                    .max_record = sizeof(link->input),
                                    .mode = mode,
                                    .lifetime_us = 40,
                                    .silence_us = 40,
                                    .residence_us = 8,
                                    .rate_hz = 1000000,
                                    .burst = 1,
                                    .window = 64};
    link->tx_slot = (xlink_transport_tx_slot_t){
        .copy_data = link->output, .copy_capacity = sizeof(link->output)};
    link->rx_slot = (xlink_transport_rx_slot_t){
        .data = link->input, .capacity = sizeof(link->input)};
    link->send = (xlink_messaging_can_tx_t){.tx = &link->tx,
                                            .scratch = link->scratch,
                                            .now = now,
                                            .clock_context = time,
                                            .generation = 1,
                                            .max_residence_us = 40,
                                            .capacity = sizeof(link->scratch),
                                            .requirements =
                                                XLINK_TRANSPORT_TRUSTED_LINK};
    link->tx_config =
        (xlink_transport_tx_config_t){.lanes = &link->tx_lane,
                                      .slots = &link->tx_slot,
                                      .count = 1,
                                      .max_active = 1,
                                      .frame_data = link->tx_frame,
                                      .frame_capacity = sizeof(link->tx_frame),
                                      .now = now,
                                      .clock_context = time,
                                      .offer = offer,
                                      .driver_context = link};
    link->rx_config =
        (xlink_transport_rx_config_t){.lanes = &link->rx_lane,
                                      .slots = &link->rx_slot,
                                      .accept = accept,
                                      .context = context,
                                      .interface_id = interface_id,
                                      .lane_count = 1,
                                      .max_active = 1};
    xlink_status_t status =
        xlink_transport_tx_init(&link->tx, &link->tx_config);
    if (status != XLINK_OK) {
        return status;
    }
    status = xlink_transport_rx_init(&link->rx, &link->rx_config);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_transport_barrier_t isolation = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    return xlink_transport_rx_bind(&link->rx, can_id, 1, &isolation, *time);
}

xlink_status_t demo_can_step(demo_link_t* link) {
    size_t worked;
    xlink_status_t status = xlink_transport_tx_step(&link->tx, 32, &worked);
    return status == XLINK_OK ? link->fault : status;
}

xlink_status_t demo_can_close(demo_link_t* link) {
    xlink_status_t status =
        xlink_transport_rx_close(&link->rx, link->rx_lane.can_id, 1);
    if (status == XLINK_OK) {
        status = xlink_transport_rx_deinit(&link->rx);
    }
    if (status == XLINK_OK) {
        status = xlink_transport_tx_stop(&link->tx, 0, 1);
    }
    return status == XLINK_OK ? xlink_transport_tx_deinit(&link->tx) : status;
}
