/**
 * \file            links.h
 * \brief           Private Linux peer links for the robot deployment
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_ROBOT_RELAY_LINKS_H
#define XLINK_ROBOT_RELAY_LINKS_H

#include "../topology.h"

#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>

enum { REF_IO_LIMIT_US = 2000000, REF_ALTERNATE_GENERATION = 2 };

typedef struct {
    uint8_t bytes[ROBOT_RECORD_CAPACITY];
    uint16_t size;
} ref_record_t;

typedef struct {
    int fd[2];
} ref_pair_t;

uint64_t ref_now(void);
bool ref_wait(int fd, short events, uint64_t deadline);
bool ref_pair_close(ref_pair_t* pair);
bool ref_udp_open(ref_pair_t* pair);
xlink_status_t ref_udp_write(int fd, const uint8_t* bytes, uint16_t size);
xlink_status_t ref_udp_read(int fd, ref_record_t* output);
bool ref_udp_transfer(const ref_pair_t* pair, unsigned source,
                      const ref_record_t* input, uint64_t deadline,
                      ref_record_t* output);

/* Each CAN sender owns one lane. Its peer copies the reassembled record.
 * The application grants another frame opportunity only after consuming the
 * previous kernel copy on this isolated bus. */
typedef struct {
    xlink_transport_tx_t tx;
    xlink_transport_tx_config_t tx_config;
    xlink_transport_tx_slot_t tx_slot;
    xlink_transport_tx_lane_t tx_lane;
    xlink_transport_rx_t rx;
    xlink_transport_rx_config_t rx_config;
    xlink_transport_rx_slot_t rx_slot;
    xlink_transport_rx_lane_t rx_lane;
    uint8_t frame[XLINK_TRANSPORT_CLASSIC_MTU];
    uint8_t send[ROBOT_RECORD_CAPACITY];
    uint8_t receive[ROBOT_RECORD_CAPACITY];
    ref_record_t complete;
    int from;
    int to;
    unsigned frames;
    xlink_status_t result;
    bool released;
    bool blocked;
    bool tx_open;
    bool rx_open;
    bool bound;
} ref_can_lane_t;

typedef struct {
    ref_pair_t pair;
    ref_can_lane_t lanes[2];
} ref_can_t;

bool ref_can_open(ref_can_t* bus, const char* name);
bool ref_can_close(ref_can_t* bus);
bool ref_can_transfer(ref_can_lane_t* lane, const ref_record_t* input,
                      uint64_t deadline, ref_record_t* output);

#endif /* XLINK_ROBOT_RELAY_LINKS_H */
