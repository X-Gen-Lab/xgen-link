/**
 * \file            transport_socketcan.c
 * \brief           Drive production endpoints over Linux Classic CAN and CAN FD
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include "transport_peer.h"

#include <errno.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xlink/ports/linux/socketcan.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s (errno %d)\n", __FILE__, __LINE__,      \
                    #expr, errno);                                             \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/* The deployment owns the socket's options, bind, poll and final close. */
static int open_can(const char* name) {
    unsigned index = if_nametoindex(name);
    if (!index)
        return -1;
    int fd = socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (fd < 0)
        return -1;
    const int enabled = 1;
    const struct sockaddr_can addr = {.can_family = AF_CAN,
                                      .can_ifindex = (int)index};
    if (setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &enabled,
                   sizeof(enabled)) ||
        bind(fd, (const struct sockaddr*)&addr, sizeof(addr))) {
        (void)close(fd);
        return -1;
    }
    return fd;
}

static int exercise(int source_fd, int target_fd, uint8_t mode, unsigned schema,
                    unsigned expected) {
    test_peer_t source = {0}, target = {0};
    CHECK(test_peer_init(&source, &test_schemas[schema], mode, true, NULL) ==
          XLINK_OK);
    CHECK(test_peer_init(&target, &test_schemas[schema], mode, false, NULL) ==
          XLINK_OK);
    const xlink_kernel_config_t* deployment[] = {&source.config,
                                                 &target.config};
    CHECK(xlink_kernel_check_partition(deployment, 2) == XLINK_OK);
    xlink_transport_tx_t tx = {0};
    uint8_t frames[64], copied[512], incoming[512], packet[512], payload[256];
    const xlink_transport_tx_lane_t lane = {.can_id = source.lane.can_id,
                                            .generation = 11,
                                            .max_record =
                                                source.lane.max_record,
                                            .max_lifetime_us = 5000,
                                            .residence_us = 100,
                                            .period_us = 1000,
                                            .burst = 1,
                                            .mode = mode};
    xlink_transport_tx_slot_t tx_slot = {.copy_data = copied,
                                         .copy_capacity = sizeof(copied)};
    const xlink_transport_tx_config_t output = {
        .lanes = &lane,
        .slots = &tx_slot,
        .count = 1,
        .max_active = 1,
        .frame_data = frames,
        .frame_capacity = sizeof(frames),
        .now = test_clock,
        .clock_context = &source,
        .offer = xlink_transport_socketcan_offer,
        .driver_context = &source_fd};
    CHECK(xlink_transport_tx_init(&tx, &output) == XLINK_OK);
    xlink_transport_rx_t rx = {0};
    xlink_transport_rx_slot_t rx_slot = {.data = incoming,
                                         .capacity = sizeof(incoming)};
    const xlink_transport_rx_config_t input = {
        .lanes = &target.lane,
        .slots = &rx_slot,
        .accept = xlink_transport_endpoint_accept,
        .context = &target.port,
        .interface_id = 23,
        .lane_count = 1,
        .max_active = 1};
    CHECK(xlink_transport_rx_init(&rx, &input) == XLINK_OK);
    const xlink_transport_barrier_t isolated = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    source.now = target.now = 100;
    CHECK(xlink_transport_rx_bind(&rx, target.lane.can_id, 11, &isolated,
                                  target.now) == XLINK_OK);
    xlink_kernel_rpc_t rpc;
    xlink_kernel_message_t message = test_message(&source.flow, &rpc, payload);
    uint16_t size;
    CHECK(xlink_transport_endpoint_encode(
              &source.port, lane.can_id, 11, &message,
              (uint8_t)(mode == XLINK_TRANSPORT_COMPACT ? 0U : 1U), source.now,
              packet, sizeof(packet), &size) == XLINK_OK);
    const xlink_transport_tx_record_t record = {.data = packet,
                                                .size = size,
                                                .deadline_us = 2000,
                                                .ownership =
                                                    XLINK_TRANSPORT_COPY};
    CHECK(xlink_transport_tx_submit(&tx, 0, 11, &record) == XLINK_OK);
    memset(packet, 0xcc, size);
    uint8_t receive_data[64];
    xlink_transport_frame_t frame;
    CHECK(xlink_transport_socketcan_read(target_fd, receive_data, &frame) ==
          XLINK_BUSY);
    for (unsigned n = 0; n < expected; ++n) {
        size_t worked;
        CHECK(xlink_transport_tx_step(&tx, 1, &worked) == XLINK_OK &&
              worked == 1U);
        struct pollfd poll_fd = {.fd = target_fd, .events = POLLIN};
        CHECK(poll(&poll_fd, 1, 2000) == 1 && (poll_fd.revents & POLLIN));
        CHECK(xlink_transport_socketcan_read(target_fd, receive_data, &frame) ==
              XLINK_OK);
        CHECK(frame.can_id == lane.can_id && frame.data == receive_data &&
              frame.flags ==
                  (XLINK_TRANSPORT_EXTENDED |
                   (mode == XLINK_TRANSPORT_SEGMENT_FD ? XLINK_TRANSPORT_FD
                                                       : 0U)));
        ++source.now;
        ++target.now;
        bool consumed = false;
        CHECK(xlink_transport_rx_feed(&rx, &frame, target.now, &consumed) ==
                  XLINK_OK &&
              consumed);
        memset(receive_data, 0xcc, sizeof(receive_data));
    }
    CHECK(!target.calls && xlink_transport_socketcan_read(
                               target_fd, receive_data, &frame) == XLINK_BUSY);
    size_t worked;
    CHECK(xlink_kernel_step(&target.kernel, 1, &worked) == XLINK_OK &&
          worked == 1U && target.calls == 1 && target.matched);
    CHECK(xlink_transport_rx_close(&rx, target.lane.can_id, 11) == XLINK_OK &&
          xlink_transport_rx_deinit(&rx) == XLINK_OK);
    CHECK(xlink_transport_tx_stop(&tx, 0, 11) == XLINK_OK &&
          xlink_transport_tx_drained(&tx, 0) &&
          xlink_transport_tx_deinit(&tx) == XLINK_OK);
    return 0;
}

static int descriptor_errors(int tx, int rx) {
    uint8_t data[64] = {5};
    xlink_transport_frame_t frame = {
        .can_id = 1, .size = 1, .data = data, .flags = XLINK_TRANSPORT_RTR};
    const xlink_transport_ticket_t ticket = {.serial = 1, .generation = 1};
    CHECK(xlink_transport_socketcan_offer(&tx, &frame, ticket) ==
          XLINK_TRANSPORT_FAILED);
    const struct can_frame standard = {.can_id = 1, .can_dlc = 1};
    CHECK(send(tx, &standard, CAN_MTU, 0) == CAN_MTU);
    CHECK(xlink_transport_socketcan_read(rx, data, &frame) == XLINK_NOT_FOUND &&
          data[0] == 5U);
    CHECK(send(tx, data, 3, 0) == 3 &&
          xlink_transport_socketcan_read(rx, data, &frame) == XLINK_CORRUPT);
    struct canfd_frame invalid = {.can_id = CAN_EFF_FLAG + 1U, .len = 9};
    CHECK(send(tx, &invalid, CANFD_MTU, 0) == CANFD_MTU);
    CHECK(xlink_transport_socketcan_read(rx, data, &frame) == XLINK_CORRUPT);
    frame.flags = XLINK_TRANSPORT_EXTENDED;
    unsigned count = 0;
    xlink_transport_offer_t result;
    do {
        result = xlink_transport_socketcan_offer(&tx, &frame, ticket);
        ++count;
    } while (result == XLINK_TRANSPORT_COPIED && count < 10000U);
    CHECK(result == XLINK_TRANSPORT_BUSY && count > 1U);
    CHECK(xlink_transport_socketcan_read(rx, data, &frame) == XLINK_OK);
    CHECK(xlink_transport_socketcan_offer(&tx, &frame, ticket) ==
          XLINK_TRANSPORT_COPIED);
    return 0;
}

int main(int argc, char** argv) {
    int fds[2];
    CHECK(argc == 1 || argc == 2);
    if (argc == 2) {
        fds[0] = open_can(argv[1]);
        fds[1] = open_can(argv[1]);
        CHECK(fds[0] >= 0 && fds[1] >= 0);
    } else {
        CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, fds) == 0);
    }
    CHECK(exercise(fds[0], fds[1], XLINK_TRANSPORT_SEGMENT_CLASSIC, 3, 76) ==
          0);
    CHECK(exercise(fds[1], fds[0], XLINK_TRANSPORT_SEGMENT_FD, 3, 6) == 0);
    CHECK(exercise(fds[0], fds[1], XLINK_TRANSPORT_COMPACT, 1, 1) == 0);
    if (argc == 1)
        CHECK(descriptor_errors(fds[0], fds[1]) == 0);
    CHECK(close(fds[0]) == 0 && close(fds[1]) == 0);
    printf("%s: 256-byte SAMPLE in 76 Classic and 6 FD frames; Compact SAMPLE "
           "in one Classic frame.\n",
           argc == 2 ? argv[1] : "datagram ABI");
    return 0;
}
