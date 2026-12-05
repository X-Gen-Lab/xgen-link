/**
 * \file            test_network_can.c
 * \brief           Prove binding identity, expiry and ownership for CAN ports
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/bindings/can/network.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static uint64_t clock_us(void* context) {
    return *(const uint64_t*)context;
}

static xlink_transport_offer_t drop_frame(void* context,
                                          const xlink_transport_frame_t* frame,
                                          xlink_transport_ticket_t ticket) {
    (void)context;
    (void)frame;
    (void)ticket;
    return XLINK_TRANSPORT_COPIED;
}

int main(void) {
    uint64_t now = 10;
    uint8_t copied[80], bytes[64], scratch[80], value = 42;
    xlink_transport_tx_t tx = {0};
    const xlink_transport_tx_lane_t lane = {.can_id = 3,
                                            .generation = 7,
                                            .max_record = sizeof(copied),
                                            .max_lifetime_us = 9,
                                            .residence_us = 3,
                                            .period_us = 1,
                                            .burst = 1,
                                            .mode = XLINK_TRANSPORT_SEGMENT_FD};
    xlink_transport_tx_slot_t slot = {.copy_data = copied,
                                      .copy_capacity = sizeof(copied)};
    const xlink_transport_tx_config_t config = {.lanes = &lane,
                                                .slots = &slot,
                                                .count = 1,
                                                .max_active = 1,
                                                .frame_data = bytes,
                                                .frame_capacity = sizeof(bytes),
                                                .now = clock_us,
                                                .clock_context = &now,
                                                .offer = drop_frame};
    CHECK(xlink_transport_tx_init(&tx, &config) == XLINK_OK);

    const xlink_network_can_path_t path = {.tx = &tx,
                                           .now = clock_us,
                                           .clock_context = &now,
                                           .residence_us = 9,
                                           .interface_id = 4,
                                           .peer = 6};
    xlink_network_can_origin_t origin = {.path = &path,
                                         .scratch = scratch,
                                         .generation = 7,
                                         .capacity = sizeof(scratch),
                                         .hop_limit = 2};
    const xlink_canonical_record_t input = {.domain = 1,
                                            .source = 1,
                                            .destination = 2,
                                            .source_endpoint = 3,
                                            .destination_endpoint = 4,
                                            .source_generation = 5,
                                            .target_generation = 6,
                                            .payload = &value,
                                            .payload_size = 1,
                                            .kind = XLINK_CANONICAL_SAMPLE,
                                            .remaining_hops = 9};
    CHECK(xlink_network_can_origin_send(&origin, &input, 30) == XLINK_DENIED);
    origin.requirements =
        XLINK_TRANSPORT_TRUSTED_LINK | XLINK_TRANSPORT_REQUIRE_AUTH;
    CHECK(xlink_network_can_origin_send(&origin, &input, 30) ==
          XLINK_UNSUPPORTED);
    origin.requirements = XLINK_TRANSPORT_TRUSTED_LINK;
    CHECK(xlink_network_can_origin_send(&origin, &input, now) == XLINK_TIMEOUT);
    CHECK(xlink_network_can_origin_send(&origin, &input, 30) == XLINK_OK);
    CHECK(xlink_network_can_origin_send(&origin, &input, 30) == XLINK_BUSY);
    memset(scratch, 0, sizeof(scratch));
    xlink_canonical_record_t read;
    CHECK(xlink_canonical_decode(copied, 48, &read) == XLINK_OK);
    CHECK(read.remaining_hops == 2 && input.remaining_hops == 9 &&
          read.payload[0] == 42);

    const xlink_router_link_t target = {.interface_id = 4, .peer = 6};
    xlink_network_can_path_t duplicate[2] = {path, path};
    xlink_network_can_tx_t egress = {.paths = duplicate, .count = 2};
    CHECK(xlink_network_can_send(&egress, &target, 7, copied, 48, 30) ==
          XLINK_DUPLICATE);
    CHECK(xlink_transport_tx_stop(&tx, 0, 7) == XLINK_OK);

    xlink_router_t router = {0};
    const xlink_transport_rx_lane_t inbound = {
        .max_record = 80, .mode = XLINK_TRANSPORT_SEGMENT_FD};
    const xlink_network_can_ingress_t bound = {
        .lane = &inbound, .generation = 11, .interface_id = 5, .link = 0};
    xlink_network_can_rx_t ingress = {.router = &router,
                                      .inputs = &bound,
                                      .now = clock_us,
                                      .clock_context = &now,
                                      .count = 1,
                                      .requirements =
                                          XLINK_TRANSPORT_TRUSTED_LINK};
    xlink_transport_rx_record_t record = {.lane = &inbound,
                                          .interface_id = 5,
                                          .generation = 10,
                                          .data = copied,
                                          .size = 48,
                                          .started_us = now,
                                          .deadline_us = 22};
    CHECK(xlink_network_can_accept(&ingress, &record) == XLINK_DENIED);
    record.generation = 11;
    record.interface_id = 6;
    CHECK(xlink_network_can_accept(&ingress, &record) == XLINK_DENIED);
    record.interface_id = 5;
    record.size = 81;
    CHECK(xlink_network_can_accept(&ingress, &record) == XLINK_NO_SPACE);
    return 0;
}
