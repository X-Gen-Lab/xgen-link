/**
 * \file            can.c
 * \brief           Duplex Classic CAN with a single observed frame per credit
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _DEFAULT_SOURCE
#include "links.h"

#include <linux/can.h>
#include <linux/can/raw.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xlink/ports/linux/socketcan.h>

static uint64_t clock_us(void* context) {
    (void)context;
    return ref_now();
}

static unsigned vcan_index(const char* name) {
    unsigned index = if_nametoindex(name);
    struct ethtool_drvinfo info = {.cmd = ETHTOOL_GDRVINFO};
    struct ifreq request = {0};
    if (!index || !if_indextoname(index, request.ifr_name)) {
        return 0;
    }
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return 0;
    }
    request.ifr_data = (char*)&info;
    bool virtual_can = ioctl(fd, SIOCETHTOOL, &request) == 0 &&
                       memcmp(info.driver, "vcan", sizeof("vcan")) == 0 &&
                       ioctl(fd, SIOCGIFFLAGS, &request) == 0 &&
                       (request.ifr_flags & IFF_UP) != 0 &&
                       ioctl(fd, SIOCGIFMTU, &request) == 0 &&
                       request.ifr_mtu >= (int)CAN_MTU;
    return close(fd) == 0 && virtual_can ? index : 0;
}

static bool bind_peer(int fd, unsigned index, uint32_t incoming) {
    const struct can_filter filter = {.can_id = incoming | CAN_EFF_FLAG,
                                      .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG |
                                                  CAN_RTR_FLAG};
    const struct sockaddr_can addr = {.can_family = AF_CAN,
                                      .can_ifindex = (int)index};
    return setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, &filter,
                      sizeof(filter)) == 0 &&
           bind(fd, (const struct sockaddr*)&addr, sizeof(addr)) == 0;
}

static void release_record(void* context, xlink_status_t result) {
    ref_can_lane_t* lane = context;
    lane->released = true;
    lane->result = result;
}

static xlink_transport_offer_t offer_frame(void* context,
                                           const xlink_transport_frame_t* frame,
                                           xlink_transport_ticket_t ticket) {
    ref_can_lane_t* lane = context;
    xlink_transport_offer_t result =
        xlink_transport_socketcan_offer(&lane->from, frame, ticket);
    lane->blocked = result == XLINK_TRANSPORT_BUSY;
    if (result == XLINK_TRANSPORT_COPIED) {
        ++lane->frames;
    }
    return result;
}

static xlink_status_t accept_record(void* context,
                                    const xlink_transport_rx_record_t* input) {
    ref_can_lane_t* lane = context;
    if (lane->complete.size || input->size > sizeof(lane->complete.bytes) ||
        input->generation != REF_ALTERNATE_GENERATION) {
        return XLINK_DENIED;
    }
    memcpy(lane->complete.bytes, input->data, input->size);
    lane->complete.size = input->size;
    return XLINK_OK;
}

static bool open_lane(ref_can_lane_t* lane, uint32_t id) {
    lane->tx_lane =
        (xlink_transport_tx_lane_t){.can_id = id,
                                    .generation = REF_ALTERNATE_GENERATION,
                                    .max_record = ROBOT_RECORD_CAPACITY,
                                    .max_lifetime_us = REF_IO_LIMIT_US,
                                    .residence_us = 1000,
                                    .period_us = 1000000,
                                    .burst = 16,
                                    .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC};
    lane->tx_slot = (xlink_transport_tx_slot_t){
        .copy_data = lane->send, .copy_capacity = sizeof(lane->send)};
    lane->tx_config =
        (xlink_transport_tx_config_t){.lanes = &lane->tx_lane,
                                      .slots = &lane->tx_slot,
                                      .count = 1,
                                      .max_active = 1,
                                      .frame_data = lane->frame,
                                      .frame_capacity = sizeof(lane->frame),
                                      .now = clock_us,
                                      .offer = offer_frame,
                                      .driver_context = lane};
    lane->rx_lane =
        (xlink_transport_rx_lane_t){.can_id = id,
                                    .peer = 1,
                                    .channel = 1,
                                    .max_record = ROBOT_RECORD_CAPACITY,
                                    .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC,
                                    .lifetime_us = REF_IO_LIMIT_US,
                                    .silence_us = 60000000,
                                    .residence_us = lane->tx_lane.residence_us,
                                    .rate_hz = 1,
                                    .burst = lane->tx_lane.burst,
                                    .window = 80};
    lane->rx_slot = (xlink_transport_rx_slot_t){
        .data = lane->receive, .capacity = sizeof(lane->receive)};
    lane->rx_config = (xlink_transport_rx_config_t){.lanes = &lane->rx_lane,
                                                    .slots = &lane->rx_slot,
                                                    .lane_count = 1,
                                                    .max_active = 1,
                                                    .interface_id = 1,
                                                    .accept = accept_record,
                                                    .context = lane};
    lane->tx_open =
        xlink_transport_tx_init(&lane->tx, &lane->tx_config) == XLINK_OK;
    lane->rx_open =
        lane->tx_open &&
        xlink_transport_rx_init(&lane->rx, &lane->rx_config) == XLINK_OK;
    /* The reference owns both peers in an isolated vcan namespace. The new
     * socket queues begin empty and neither peer has submitted any frames. */
    const xlink_transport_barrier_t proof = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    lane->bound = lane->rx_open && xlink_transport_rx_bind(
                                       &lane->rx, id, REF_ALTERNATE_GENERATION,
                                       &proof, ref_now()) == XLINK_OK;
    return lane->bound;
}

static bool open_pair(ref_pair_t* pair, unsigned index, const uint32_t ids[2]) {
    int controller =
        socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (controller < 0) {
        return false;
    }
    int device =
        socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (device < 0 || !bind_peer(controller, index, ids[1]) ||
        !bind_peer(device, index, ids[0])) {
        if (device >= 0) {
            (void)close(device);
        }
        (void)close(controller);
        return false;
    }
    *pair = (ref_pair_t){{controller, device}};
    return true;
}

bool ref_can_open(ref_can_t* bus, const char* name) {
    const uint32_t ids[2] = {UINT32_C(0x08000201), UINT32_C(0x08000202)};
    unsigned index = vcan_index(name);
    if (!index || !open_pair(&bus->pair, index, ids)) {
        return false;
    }
    for (unsigned i = 0; i < 2; ++i) {
        ref_can_lane_t* lane = &bus->lanes[i];
        lane->from = bus->pair.fd[i];
        lane->to = bus->pair.fd[1U - i];
        if (!open_lane(lane, ids[i])) {
            (void)ref_can_close(bus);
            return false;
        }
    }
    return true;
}

bool ref_can_close(ref_can_t* bus) {
    bool ok = true;
    for (unsigned i = 0; i < 2; ++i) {
        ref_can_lane_t* lane = &bus->lanes[i];
        if (lane->tx_open) {
            size_t work;
            /* SocketCAN copied every offered frame before returning. Stop
             * still owes release of a record cancelled during a failed read. */
            ok = xlink_transport_tx_stop(
                     &lane->tx, 0, REF_ALTERNATE_GENERATION) == XLINK_OK &&
                 ok;
            ok = xlink_transport_tx_step(&lane->tx, 1, &work) == XLINK_OK && ok;
            ok = xlink_transport_tx_drained(&lane->tx, 0) && ok;
            ok = xlink_transport_tx_deinit(&lane->tx) == XLINK_OK && ok;
            lane->tx_open = false;
        }
        if (lane->bound) {
            ok = xlink_transport_rx_close(&lane->rx, lane->rx_lane.can_id,
                                          REF_ALTERNATE_GENERATION) ==
                     XLINK_OK &&
                 ok;
            lane->bound = false;
        }
        if (lane->rx_open) {
            ok = xlink_transport_rx_deinit(&lane->rx) == XLINK_OK && ok;
            lane->rx_open = false;
        }
    }
    return ref_pair_close(&bus->pair) && ok;
}

static bool receive_frame(ref_can_lane_t* lane, uint64_t deadline) {
    uint8_t bytes[XLINK_TRANSPORT_FD_MTU];
    xlink_transport_frame_t frame;
    xlink_status_t status;
    do {
        if (!ref_wait(lane->to, POLLIN, deadline)) {
            return false;
        }
        status = xlink_transport_socketcan_read(lane->to, bytes, &frame);
    } while (status == XLINK_BUSY);
    bool consumed;
    return status == XLINK_OK &&
           xlink_transport_rx_feed(&lane->rx, &frame, ref_now(), &consumed) ==
               XLINK_OK &&
           consumed;
}

bool ref_can_transfer(ref_can_lane_t* lane, const ref_record_t* input,
                      uint64_t deadline, ref_record_t* output) {
    const xlink_transport_tx_record_t record = {.data = input->bytes,
                                                .size = input->size,
                                                .deadline_us = deadline,
                                                .ownership =
                                                    XLINK_TRANSPORT_COPY,
                                                .release = release_record,
                                                .context = lane};
    lane->frames = 0;
    lane->complete.size = 0;
    lane->released = false;
    lane->blocked = false;
    if (xlink_transport_tx_submit(&lane->tx, 0, REF_ALTERNATE_GENERATION,
                                  &record) != XLINK_OK) {
        return false;
    }
    while (!lane->released && ref_now() < deadline) {
        size_t worked;
        unsigned sent = lane->frames;
        if (xlink_transport_tx_step(&lane->tx, 1, &worked) != XLINK_OK ||
            !worked) {
            return false;
        }
        if (sent != lane->frames && !receive_frame(lane, deadline)) {
            return false;
        }
        if (lane->blocked) {
            if (!ref_wait(lane->from, POLLOUT, deadline) ||
                xlink_transport_tx_writable(
                    &lane->tx, 0, REF_ALTERNATE_GENERATION) != XLINK_OK) {
                return false;
            }
            lane->blocked = false;
        }
    }
    if (!lane->released || lane->result != XLINK_OK || !lane->complete.size ||
        ref_now() >= deadline) {
        return false;
    }
    *output = lane->complete;
    return true;
}
