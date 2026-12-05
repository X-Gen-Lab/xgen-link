/**
 * \file            can_link.h
 * \brief           Static CAN configuration for the lost-response exercise
 * \author          X-Gen Lab
 */
#ifndef XLINK_DEMO_CAN_LINK_H
#define XLINK_DEMO_CAN_LINK_H

#include <xlink/bindings/can/messaging.h>

typedef struct {
    uint64_t* time;
    xlink_transport_tx_t tx;
    xlink_transport_rx_t rx;
    xlink_transport_tx_slot_t tx_slot;
    xlink_transport_rx_slot_t rx_slot;
    xlink_transport_tx_lane_t tx_lane;
    xlink_transport_rx_lane_t rx_lane;
    xlink_transport_tx_config_t tx_config;
    xlink_transport_rx_config_t rx_config;
    xlink_messaging_can_tx_t send;
    xlink_messaging_can_rx_t accept;
    uint8_t tx_frame[64];
    uint8_t output[96];
    uint8_t input[96];
    uint8_t scratch[96];
    size_t frames;
    xlink_status_t fault;
#ifdef XLINK_DEMO_SOCKETCAN
    int source_fd;
    int target_fd;
#endif
} demo_link_t;

xlink_status_t demo_can_init(demo_link_t* link, uint32_t can_id, uint64_t* time,
                             uint8_t mode, xlink_messaging_accept_fn accept,
                             void* context);
xlink_status_t demo_can_init_raw(demo_link_t* link, uint32_t can_id,
                                 uint16_t interface_id, uint64_t* time,
                                 uint8_t mode,
                                 xlink_transport_rx_accept_fn accept,
                                 void* context);
xlink_status_t demo_can_step(demo_link_t* link);
xlink_status_t demo_can_close(demo_link_t* link);

#endif /* XLINK_DEMO_CAN_LINK_H */
