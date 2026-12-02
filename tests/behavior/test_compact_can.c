/**
 * \file            test_compact_can.c
 * \brief           End-to-end Classic CAN recovery and frame counts
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/compact_can.h>
#include <xlink/runtime.h>
#include <xlink/wire.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "compact CAN:%d: %s\n", __LINE__, #expr);          \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_can_frame_t frame;
    size_t frames;
    size_t data_bytes;
    bool busy;
} bus_t;

typedef struct {
    uint8_t bytes[32];
    size_t size;
    uint32_t neighbor;
    unsigned calls;
    bool busy;
} received_t;

static xlink_status_t write_frame(void* context,
                                  const xlink_can_frame_t* frame) {
    bus_t* bus = context;
    if (bus->busy) {
        return XLINK_BUSY;
    }
    bus->frame = *frame;
    ++bus->frames;
    bus->data_bytes += frame->size;
    return XLINK_OK;
}

static xlink_status_t receive_packet(void* context, uint32_t neighbor,
                                     const uint8_t* packet, size_t size) {
    received_t* result = context;
    if (result->busy) {
        return XLINK_BUSY;
    }
    if (size > sizeof(result->bytes)) {
        return XLINK_NO_SPACE;
    }
    memcpy(result->bytes, packet, size);
    result->size = size;
    result->neighbor = neighbor;
    ++result->calls;
    return XLINK_OK;
}

static xlink_status_t ingress(void* context, uint32_t previous,
                              const uint8_t* packet, size_t size) {
    return xlink_runtime_ingress(context, 1, previous, packet, size);
}

static xlink_status_t delivered(void* context, const xlink_msg_t* message,
                                uint32_t now_ms) {
    (void)now_ms;
    received_t* result = context;
    xlink_status_t status = xlink_wire_encode(
        message, result->bytes, sizeof(result->bytes), &result->size);
    if (status == XLINK_OK) {
        ++result->calls;
    }
    return status;
}

/* The application's ordinary submit/poll/callback path, with distinct
 * runtime owners at the two ends of one physical channel. */
static int runtime_delivery(const xlink_msg_t* message, const uint8_t* expected,
                            size_t size, xlink_compact_can_t* sender,
                            xlink_compact_can_t* receiver, bus_t* bus) {
    union {
        max_align_t alignment;
        uint8_t bytes[1024];
    } tx_memory, rx_memory;

    received_t tx_result = {0}, rx_result = {0};
    const xlink_queue_class_t queue = {.packet_size = 26, .count = 1};
    const xlink_node_config_t tx_node = {.id = message->source,
                                         .session = message->session,
                                         .receive = delivered,
                                         .context = &tx_result};
    const xlink_node_config_t rx_node = {.id = message->destination,
                                         .session = 1,
                                         .receive = delivered,
                                         .context = &rx_result};
    const xlink_interface_t tx_iface = {.id = 1,
                                        .max_packet = 26,
                                        .context = sender,
                                        .transmit = xlink_compact_can_send};
    const xlink_interface_t rx_iface = {.id = 1,
                                        .max_packet = 26,
                                        .context = receiver,
                                        .transmit = xlink_compact_can_send};
    const xlink_route_t route = {.first = message->destination,
                                 .last = message->destination,
                                 .interface_id = 1,
                                 .next_hop = 8};
    const xlink_runtime_config_t tx_config = {.nodes = &tx_node,
                                              .node_count = 1,
                                              .queues = &queue,
                                              .queue_class_count = 1,
                                              .interfaces = &tx_iface,
                                              .interface_count = 1,
                                              .routes = &route,
                                              .route_count = 1};
    const xlink_runtime_config_t rx_config = {.nodes = &rx_node,
                                              .node_count = 1,
                                              .queues = &queue,
                                              .queue_class_count = 1,
                                              .interfaces = &rx_iface,
                                              .interface_count = 1};
    xlink_runtime_t *tx, *rx;
    CHECK(xlink_runtime_init(&tx_config, tx_memory.bytes,
                             sizeof(tx_memory.bytes), &tx) == XLINK_OK);
    CHECK(xlink_runtime_init(&rx_config, rx_memory.bytes,
                             sizeof(rx_memory.bytes), &rx) == XLINK_OK);
    CHECK(xlink_runtime_send(tx, message) == XLINK_OK);
    size_t attempts;
    const size_t before = bus->frames;
    CHECK(xlink_runtime_poll(tx, 1, 1, &attempts) == XLINK_OK &&
          attempts == 1 && bus->frames == before + 1U);
    CHECK(xlink_compact_can_input(receiver, &bus->frame, ingress, rx) ==
          XLINK_OK);
    CHECK(rx_result.calls == 0);
    CHECK(xlink_runtime_poll(rx, 1, 1, &attempts) == XLINK_OK && attempts == 1);
    CHECK(rx_result.calls == 1U && rx_result.size == size &&
          memcmp(rx_result.bytes, expected, size) == 0);
    CHECK(xlink_runtime_destroy(rx) == XLINK_OK);
    CHECK(xlink_runtime_destroy(tx) == XLINK_OK);
    return 0;
}

int main(void) {
    const xlink_compact_can_flow_t flow = {.source = 0x123,
                                           .destination = 0x456,
                                           .port = 0x44,
                                           .session = 0x44332211,
                                           .source_station = 7,
                                           .destination_station = 8,
                                           .priority = 2,
                                           .type = XLINK_DATA};
    uint8_t descriptor[XLINK_COMPACT_CAN_DESCRIPTOR_SIZE];
    CHECK(xlink_compact_can_describe(&flow, descriptor) == XLINK_OK);
    static const uint8_t contract[] = {1,    2,    1,    1, 0x23, 1,
                                       0x56, 4,    0x44, 0, 0x11, 0x22,
                                       0x33, 0x44, 7,    0, 8,    0};
    CHECK(sizeof(descriptor) == sizeof(contract) &&
          memcmp(contract, descriptor, sizeof(contract)) == 0);
    bus_t bus = {0};
    xlink_compact_can_t sender = {0}, receiver = {0};
    CHECK(xlink_compact_can_init(&sender, 7, &flow, 1, descriptor,
                                 sizeof(descriptor), write_frame,
                                 &bus) == XLINK_OK);
    CHECK(xlink_compact_can_init(&receiver, 8, &flow, 1, descriptor,
                                 sizeof(descriptor), NULL, NULL) == XLINK_OK);
    for (size_t i = 0; i < sizeof(descriptor); ++i) {
        uint8_t wrong[sizeof(descriptor)];
        memcpy(wrong, descriptor, sizeof(wrong));
        wrong[i] ^= 1U;
        CHECK(xlink_compact_can_init(&receiver, 8, &flow, 1, wrong,
                                     sizeof(wrong), NULL,
                                     NULL) == XLINK_DENIED);
    }
    static const uint8_t data[] = {1, 2, 0, 4, 0, 6, 7};
    xlink_msg_t m = {.type = XLINK_DATA,
                     .source = flow.source,
                     .destination = flow.destination,
                     .session = flow.session,
                     .port = flow.port,
                     .priority = 2,
                     .hops = 1,
                     .sequence = 0x9876,
                     .payload = data,
                     .payload_len = 4};
    uint8_t packet[96];
    size_t len;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK &&
          len == 26);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) == XLINK_OK);
    CHECK(bus.frames == 1 && bus.data_bytes == 8 && !bus.frame.fd);
    CHECK(xlink_compact_can_identifier(bus.frame.identifier));
    CHECK((bus.frame.identifier >> 26U) == 2U &&
          ((bus.frame.identifier >> 16U) & 1023U) == 0U);
    uint16_t crc_low =
        (uint16_t)(packet[len - 4U] | ((uint16_t)packet[len - 3U] << 8U));
    CHECK((bus.frame.identifier & 0xffffU) == crc_low &&
          memcmp(bus.frame.data + 2U, packet + len - 2U, 2U) == 0);
    CHECK(bus.frame.data[0] == 0x76 && bus.frame.data[1] == 0x98 &&
          memcmp(bus.frame.data + 4U, data, 4U) == 0);
    static const uint8_t golden_wire[] = {
        0x11, 0x02, 0x01, 0x12, 0x23, 0x01, 0x56, 0x04, 0x44,
        0x00, 0x76, 0x98, 0x11, 0x22, 0x33, 0x44, 0x04, 0x00,
        0x01, 0x02, 0x00, 0x04, 0xc7, 0xb7, 0xf0, 0xfb};
    static const uint8_t golden_can[] = {0x76, 0x98, 0xf0, 0xfb,
                                         0x01, 0x02, 0x00, 0x04};
    CHECK(len == sizeof(golden_wire) && memcmp(golden_wire, packet, len) == 0);
    CHECK(bus.frame.identifier == UINT32_C(0x0800b7c7) &&
          memcmp(bus.frame.data, golden_can, sizeof(golden_can)) == 0);
    received_t received = {0};
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) == XLINK_OK);
    CHECK(received.size == len && received.neighbor == 7 &&
          memcmp(received.bytes, packet, len) == 0);

#if XLINK_HAS_FRAGMENTATION
    bus_t ordinary = {0};
    xlink_can_tx_t segments;
    uint8_t storage[64];
    CHECK(xlink_can_tx_init(&segments, 7, 1, 8, storage, sizeof(storage),
                            write_frame, &ordinary) == XLINK_OK);
    CHECK(xlink_can_send(&segments, 8, packet, len, 2) == XLINK_OK);
    CHECK(xlink_can_flush(&segments, 8) == XLINK_OK);
    CHECK(ordinary.frames == 6 && ordinary.data_bytes == 44);
    CHECK(!xlink_compact_can_identifier(ordinary.frame.identifier));
#endif

    /* Replays stay identifiable as the same endpoint sequence; ordering is
     * an application policy for this best-effort flow. */
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) == XLINK_OK &&
          received.calls == 2);
    const xlink_can_frame_t valid = bus.frame;
    /* All 32 check bits arrive from the sender across the payload and EFF ID.
     */
    for (unsigned bit = 0; bit < 32; ++bit) {
        bus.frame = valid;
        if (bit < 16U) {
            bus.frame.identifier ^= UINT32_C(1) << bit;
        } else {
            bus.frame.data[2U + (bit - 16U) / 8U] ^=
                (uint8_t)(1U << (bit % 8U));
        }
        CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                      &received) == XLINK_CORRUPT);
    }
    for (size_t i = 0; i < 8; ++i) {
        bus.frame = valid;
        bus.frame.data[i] ^= 1;
        CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                      &received) == XLINK_CORRUPT);
    }
    bus.frame = valid;
    bus.frame.identifier ^= 1;
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) == XLINK_CORRUPT);
    bus.frame = valid;
    bus.frame.fd = true;
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) != XLINK_OK);
    bus.frame = valid;
    bus.frame.size = 1;
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) != XLINK_OK);
    bus.frame = valid;
    bus.frame.identifier ^= 1UL << 26;
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) == XLINK_NOT_FOUND);
    CHECK(received.calls == 2);
    CHECK(!xlink_compact_can_identifier(UINT32_C(0x20000003)));
    CHECK(!xlink_compact_can_identifier(UINT32_C(0x00010003)));
    CHECK(xlink_compact_can_input(&sender, &valid, receive_packet, &received) ==
          XLINK_NOT_FOUND);
    xlink_compact_can_flow_t stale_flow = flow;
    stale_flow.session++;
    uint8_t stale_descriptor[sizeof(descriptor)];
    CHECK(xlink_compact_can_describe(&stale_flow, stale_descriptor) ==
          XLINK_OK);
    xlink_compact_can_t stale_receiver;
    CHECK(xlink_compact_can_init(&stale_receiver, 8, &stale_flow, 1,
                                 stale_descriptor, sizeof(stale_descriptor),
                                 NULL, NULL) == XLINK_OK);
    CHECK(xlink_compact_can_input(&stale_receiver, &valid, receive_packet,
                                  &received) == XLINK_CORRUPT &&
          received.calls == 2);
    xlink_compact_can_flow_t colliding[] = {flow, flow};
    colliding[1].port++;
    uint8_t descriptors[2 * XLINK_COMPACT_CAN_DESCRIPTOR_SIZE];
    CHECK(xlink_compact_can_describe(&colliding[0], descriptors) == XLINK_OK);
    CHECK(xlink_compact_can_describe(
              &colliding[1], descriptors + sizeof(descriptor)) == XLINK_OK);
    CHECK(xlink_compact_can_init(&receiver, 8, colliding, 2, descriptors,
                                 sizeof(descriptors), NULL,
                                 NULL) == XLINK_INVALID);
    colliding[1].priority = 1;
    CHECK(xlink_compact_can_describe(
              &colliding[1], descriptors + sizeof(descriptor)) == XLINK_OK);
    CHECK(xlink_compact_can_init(&receiver, 8, colliding, 2, descriptors,
                                 sizeof(descriptors), NULL, NULL) == XLINK_OK);
    bus.frame = valid;
    received.busy = true;
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) == XLINK_BUSY);
    received.busy = false;
    CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                  &received) == XLINK_OK &&
          received.calls == 3);
    bus.busy = true;
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) == XLINK_BUSY &&
          bus.frames == 1);
    bus.busy = false;

    packet[len - 1U] ^= 1U;
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) == XLINK_CORRUPT);
    packet[len - 1U] ^= 1U;
    CHECK(xlink_compact_can_send(&sender, 9, packet, len, 2) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 1) == XLINK_INVALID);
    CHECK(runtime_delivery(&m, packet, len, &sender, &receiver, &bus) == 0);
    m.payload_len = 5;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) == XLINK_NO_SPACE);
    m.payload_len = 6;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) == XLINK_NO_SPACE);
#if XLINK_HAS_FRAGMENTATION
    ordinary = (bus_t){0};
    CHECK(xlink_can_send(&segments, 8, packet, len, 2) == XLINK_OK);
    CHECK(xlink_can_flush(&segments, 8) == XLINK_OK && ordinary.frames == 6 &&
          ordinary.data_bytes == 46);
#endif
    m.payload_len = 4;
    m.flags = XLINK_F_RELIABLE;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) ==
          XLINK_UNSUPPORTED);
    m.flags = 0;
    m.hops = 2;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) ==
          XLINK_UNSUPPORTED);
    m.hops = 1;
    m.type = XLINK_REQUEST;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) ==
          XLINK_UNSUPPORTED);
    m.type = XLINK_DATA;
    const uint8_t optional[] = {1, 0};
    m.extensions = optional;
    m.extensions_len = 2;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) ==
          XLINK_UNSUPPORTED);
    const uint8_t sec[14] = {0x82, 12};
    const uint8_t tag[16] = {0};
    m.flags = XLINK_F_SECURE;
    m.extensions = sec;
    m.extensions_len = 14;
    m.payload = tag;
    m.payload_len = 16;
    CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) == XLINK_OK);
    CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) ==
          XLINK_UNSUPPORTED);

    xlink_compact_can_flow_t event = flow;
    event.type = XLINK_EVENT;
    CHECK(xlink_compact_can_describe(&event, descriptor) == XLINK_OK);
    CHECK(xlink_compact_can_init(&sender, 7, &event, 1, descriptor,
                                 sizeof(descriptor), write_frame,
                                 &bus) == XLINK_OK);
    CHECK(xlink_compact_can_init(&receiver, 8, &event, 1, descriptor,
                                 sizeof(descriptor), NULL, NULL) == XLINK_OK);
    m.flags = 0;
    m.type = XLINK_EVENT;
    m.extensions_len = 0;
    m.payload = data;
    const uint16_t sequences[] = {0xffff, 0, 0x7fff};
    for (size_t j = 0; j < 3; ++j) {
        m.sequence = sequences[j];
        for (uint16_t i = 0; i <= 4; ++i) {
            m.payload_len = i;
            CHECK(xlink_wire_encode(&m, packet, sizeof(packet), &len) ==
                  XLINK_OK);
            CHECK(xlink_compact_can_send(&sender, 8, packet, len, 2) ==
                  XLINK_OK);
            CHECK(bus.frame.size == 4U + i);
            CHECK(xlink_compact_can_input(&receiver, &bus.frame, receive_packet,
                                          &received) == XLINK_OK);
            CHECK(received.size == len &&
                  memcmp(received.bytes, packet, len) == 0);
        }
    }
    return 0;
}
