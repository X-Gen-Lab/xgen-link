/**
 * \file            test_bindings.c
 * \brief           Stream, bus and datagram binding contracts
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/config.h>

#define CHECK(v)                                                               \
    do {                                                                       \
        if (!(v)) {                                                            \
            fprintf(stderr, "failed at %d: %s\n", __LINE__, #v);               \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    size_t calls;
    size_t len;
    bool busy;
    uint32_t neighbor;
    uint8_t data[1024];
} sink_t;

static xlink_status_t capture(void* ctx, uint32_t neighbor, const uint8_t* data,
                              size_t len) {
    sink_t* sink = ctx;
    if (sink->busy) {
        return XLINK_BUSY;
    }
    if (len > sizeof(sink->data)) {
        return XLINK_NO_SPACE;
    }
    ++sink->calls;
    sink->neighbor = neighbor;
    sink->len = len;
    memcpy(sink->data, data, len);
    return XLINK_OK;
}

static int stream_roundtrip(xlink_stream_kind_t kind) {
    uint8_t input[512], frame[532], work[532];
    xlink_stream_rx_t rx;
    sink_t sink = {0};
    for (size_t i = 0; i < sizeof(input); ++i) {
        input[i] = (uint8_t)(i + 1U);
    }
    CHECK(xlink_stream_init(&rx, kind, work, sizeof(work), sizeof(input)) ==
          XLINK_OK);
    size_t len = 0, used = 0;
    CHECK(xlink_stream_encode(kind, input, sizeof(input), frame, sizeof(frame),
                              &len) == XLINK_OK);
    for (size_t i = 0; i + 1U < len; ++i) {
        CHECK(xlink_stream_feed(&rx, 7, frame + i, 1, &used, capture, &sink) ==
                  XLINK_OK &&
              used == 1);
    }
    sink.busy = true;
    CHECK(xlink_stream_feed(&rx, 7, frame + len - 1, 1, &used, capture,
                            &sink) == XLINK_BUSY &&
          used == 1);
    sink.busy = false;
    CHECK(xlink_stream_feed(&rx, 7, NULL, 0, &used, capture, &sink) ==
              XLINK_OK &&
          used == 0);
    CHECK(sink.calls == 1 && sink.neighbor == 7 && sink.len == sizeof(input) &&
          !memcmp(input, sink.data, sizeof(input)));
    if (kind == XLINK_STREAM_COBS) {
        frame[2] ^= 0x10;
        CHECK(xlink_stream_feed(&rx, 7, frame, len, &used, capture, &sink) ==
                  XLINK_CORRUPT &&
              used == len);
        frame[2] ^= 0x10;
        CHECK(xlink_stream_feed(&rx, 7, frame, len, &used, capture, &sink) ==
                  XLINK_OK &&
              sink.calls == 2);
    }
    return 0;
}

typedef struct {
    bool busy;
    size_t count;
    xlink_can_frame_t frames[32];
} can_sink_t;

static xlink_status_t frame_capture(void* context,
                                    const xlink_can_frame_t* frame) {
    can_sink_t* sink = context;
    if (sink->busy) {
        return XLINK_BUSY;
    }
    if (sink->count == sizeof(sink->frames) / sizeof(sink->frames[0])) {
        return XLINK_NO_SPACE;
    }
    sink->frames[sink->count++] = *frame;
    return XLINK_OK;
}

static int bus_check(uint8_t frame_size, size_t payload_size) {
    uint8_t packet[100], staging[100], arena[200];
    for (size_t i = 0; i < sizeof(packet); ++i) {
        packet[i] = (uint8_t)(i + 1U);
    }
    can_sink_t bus = {0};
    xlink_can_tx_t tx;
    xlink_can_rx_t rx;
    xlink_reassembly_slot_t slots[2];
    sink_t sink = {0};
    CHECK(xlink_can_tx_init(&tx, 7, 19, frame_size, staging, sizeof(staging),
                            frame_capture, &bus) == XLINK_OK);
    CHECK(xlink_can_rx_init(&rx, 10, 19, frame_size, 100, slots, 2, arena,
                            sizeof(arena), 10) == XLINK_OK);
#if !XLINK_HAS_FRAGMENTATION
    if (payload_size > (size_t)frame_size - 3U) {
        CHECK(xlink_can_send(&tx, 10, packet, payload_size, 3) ==
              XLINK_UNSUPPORTED);
        return 0;
    }
#endif
    CHECK(xlink_can_send(&tx, 10, packet, payload_size, 3) == XLINK_OK);
    CHECK(xlink_can_send(&tx, 10, packet, payload_size, 3) == XLINK_BUSY);
    uint8_t original = packet[0];
    packet[0] ^= 0x40U;
    bus.busy = true;
    CHECK(xlink_can_flush(&tx, 5) == XLINK_BUSY && tx.offset == 0 &&
          bus.count == 0);
    bus.busy = false;
    CHECK(xlink_can_flush(&tx, 1) == XLINK_OK && bus.count == 1);
    CHECK(xlink_can_flush(&tx, 64) == XLINK_OK && tx.size == 0);
    CHECK(bus.frames[0].identifier ==
          (((uint32_t)3 << 26U) | ((uint32_t)10 << 16U) | ((uint32_t)7 << 6U) |
           19U));
    xlink_can_frame_t foreign = bus.frames[0];
    foreign.identifier ^= UINT32_C(1) << 16U;
    CHECK(xlink_can_input(&rx, 5, &foreign, capture, &sink) == XLINK_NOT_FOUND);
    if (bus.count > 1U) {
        CHECK(xlink_can_input(&rx, 10, &bus.frames[1], capture, &sink) ==
              XLINK_NOT_FOUND);
        CHECK(xlink_can_input(&rx, UINT32_MAX - 3U, &bus.frames[0], capture,
                              &sink) == XLINK_OK);
        CHECK(xlink_can_input(&rx, UINT32_MAX - 3U, &bus.frames[0], capture,
                              &sink) == XLINK_DUPLICATE);
        CHECK(xlink_can_maintain(&rx, 6, capture, &sink) == XLINK_TIMEOUT);
        if (bus.count > 2U) {
            CHECK(xlink_can_input(&rx, 10, &bus.frames[0], capture, &sink) ==
                  XLINK_OK);
            CHECK(xlink_can_input(&rx, 10, &bus.frames[2], capture, &sink) ==
                  XLINK_CORRUPT);
            CHECK(xlink_can_maintain(&rx, 20, capture, &sink) == XLINK_TIMEOUT);
        }
    }
    sink.busy = true;
    for (size_t i = 0; i < bus.count; ++i) {
        CHECK(xlink_can_input(&rx, 30, &bus.frames[i], capture, &sink) ==
              XLINK_OK);
    }
    CHECK(xlink_can_maintain(&rx, 30, capture, &sink) == XLINK_BUSY &&
          sink.calls == 0U);
    sink.busy = false;
    CHECK(xlink_can_maintain(&rx, 31, capture, &sink) == XLINK_OK &&
          sink.calls == 1);
    CHECK(sink.len == payload_size && sink.neighbor == 7 &&
          sink.data[0] == original &&
          !memcmp(sink.data + 1, packet + 1, payload_size - 1));
    if (frame_size == 64 && bus.count == 1 &&
        bus.frames[0].size > payload_size + 3U) {
        bus.frames[0].data[bus.frames[0].size - 1U] = 1U;
        CHECK(xlink_can_input(&rx, 33, &bus.frames[0], capture, &sink) ==
              XLINK_CORRUPT);
        CHECK(sink.calls == 1 && slots[0].size == 0U);
    }
    return 0;
}

static int interleaved_can(void) {
#if XLINK_HAS_FRAGMENTATION
    uint8_t data_a[11] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11},
            data_b[9] = {21, 22, 23, 24, 25, 26, 27, 28, 29};
    uint8_t staging[16], arena[32];
    xlink_can_tx_t tx;
    xlink_can_rx_t rx;
    xlink_reassembly_slot_t slots[2];
    can_sink_t bus = {0};
    sink_t sink = {0};
    CHECK(xlink_can_rx_init(&rx, 3, 12, 8, 16, slots, 2, arena, sizeof(arena),
                            25) == XLINK_OK);
    CHECK(xlink_can_tx_init(&tx, 1, 12, 8, staging, sizeof(staging),
                            frame_capture, &bus) == XLINK_OK);
    CHECK(xlink_can_send(&tx, 3, data_a, sizeof(data_a), 4) == XLINK_OK);
    CHECK(xlink_can_flush(&tx, 3) == XLINK_OK && bus.count == 3);
    CHECK(xlink_can_tx_init(&tx, 2, 12, 8, staging, sizeof(staging),
                            frame_capture, &bus) == XLINK_OK);
    CHECK(xlink_can_send(&tx, 3, data_b, sizeof(data_b), 4) == XLINK_OK);
    CHECK(xlink_can_flush(&tx, 2) == XLINK_OK && bus.count == 5);
    CHECK(xlink_can_input(&rx, 0, &bus.frames[0], capture, &sink) == XLINK_OK);
    CHECK(xlink_can_input(&rx, 1, &bus.frames[3], capture, &sink) == XLINK_OK);
    CHECK(xlink_can_input(&rx, 2, &bus.frames[1], capture, &sink) == XLINK_OK);
    CHECK(xlink_can_input(&rx, 3, &bus.frames[4], capture, &sink) == XLINK_OK &&
          sink.neighbor == 2 && sink.len == sizeof(data_b) &&
          !memcmp(sink.data, data_b, sizeof(data_b)));
    CHECK(xlink_can_input(&rx, 4, &bus.frames[2], capture, &sink) == XLINK_OK &&
          sink.neighbor == 1 && sink.len == sizeof(data_a) &&
          !memcmp(sink.data, data_a, sizeof(data_a)));
#endif
    return 0;
}

typedef struct {
    bool de;
    bool idle;
    bool busy;
    size_t starts;
} uart_t;

static void set_direction(void* context, bool enabled) {
    ((uart_t*)context)->de = enabled;
}

static bool drained(void* context) {
    return ((uart_t*)context)->idle;
}

static xlink_status_t start_driver(void* context, const uint8_t* bytes,
                                   size_t size) {
    uart_t* uart = context;
    if (!uart->de || size < 2 || bytes[size - 1] != 0) {
        return XLINK_INVALID;
    }
    if (uart->busy) {
        return XLINK_BUSY;
    }
    uart->starts++;
    return XLINK_OK;
}

static int half_duplex(void) {
    uint8_t work[32], packet[8] = {1, 2, 3};
    uart_t uart = {0};
    xlink_rs485_t bus;
    const xlink_rs485_ops_t ops = {set_direction, start_driver, drained};
    CHECK(xlink_rs485_init(&bus, &ops, &uart, work, sizeof(work), 2, 4) ==
          XLINK_OK);
    CHECK(xlink_rs485_send(&bus, 1, packet, sizeof(packet), 0) == XLINK_OK);
    CHECK(xlink_rs485_poll(&bus, 0, false) == XLINK_OK && !uart.de);
    CHECK(xlink_rs485_poll(&bus, 1, true) == XLINK_OK && uart.de);
    CHECK(xlink_rs485_poll(&bus, 2, true) == XLINK_OK && uart.starts == 0);
    uart.busy = true;
    CHECK(xlink_rs485_poll(&bus, 3, true) == XLINK_BUSY && !uart.de);
    uart.busy = false;
    CHECK(xlink_rs485_poll(&bus, 4, true) == XLINK_OK && uart.de);
    CHECK(xlink_rs485_poll(&bus, 6, true) == XLINK_OK && uart.starts == 1);
    CHECK(xlink_rs485_poll(&bus, 7, false) == XLINK_OK && uart.de);
    uart.idle = true;
    CHECK(xlink_rs485_poll(&bus, 8, false) == XLINK_OK && !uart.de &&
          xlink_rs485_pending(&bus));
    CHECK(xlink_rs485_poll(&bus, 12, false) == XLINK_OK &&
          !xlink_rs485_pending(&bus));
    return 0;
}

static int datagram_and_spi(void) {
    uint8_t packet[9] = {1, 2, 0, 3, 7, 8}, transaction[32];
    sink_t sink = {0};
    CHECK(xlink_ble_att_capacity(23) == 20 &&
          xlink_ble_att_capacity(517) == 512 && xlink_ble_att_capacity(1) == 0);
    CHECK(xlink_datagram_input(8, 1, packet, 9, capture, &sink) ==
              XLINK_NO_SPACE &&
          sink.calls == 0);
    CHECK(xlink_datagram_input(9, 1, packet, 9, capture, &sink) == XLINK_OK &&
          sink.calls == 1);
    CHECK(xlink_spi_encode(NULL, 0, transaction, sizeof(transaction)) ==
          XLINK_OK);
    CHECK(xlink_spi_input(16, 4, transaction, sizeof(transaction), capture,
                          &sink) == XLINK_OK &&
          sink.calls == 1);
    CHECK(xlink_spi_encode(packet, sizeof(packet), transaction,
                           sizeof(transaction)) == XLINK_OK);
    CHECK(xlink_spi_input(16, 4, transaction, sizeof(transaction), capture,
                          &sink) == XLINK_OK &&
          sink.calls == 2 && sink.neighbor == 4 &&
          !memcmp(sink.data, packet, 9));
    transaction[7] ^= 1U;
    CHECK(xlink_spi_input(16, 4, transaction, sizeof(transaction), capture,
                          &sink) == XLINK_CORRUPT &&
          sink.calls == 2);
    transaction[7] ^= 1U;
    transaction[31] = 1;
    CHECK(xlink_spi_input(16, 4, transaction, sizeof(transaction), capture,
                          &sink) == XLINK_CORRUPT);
    return 0;
}

static int stream_limits(void) {
    uint8_t pool[48], input[64], packet[12] = {0}, frame[40];
    xlink_stream_rx_t rx;
    sink_t sink = {0};
    size_t used, len;
    CHECK(xlink_stream_init(&rx, XLINK_STREAM_COBS, pool, sizeof(pool), 12) ==
          XLINK_OK);
    memset(input, 1, sizeof(input));
    input[sizeof(input) - 1] = 0;
    CHECK(xlink_stream_feed(&rx, 1, input, sizeof(input), &used, capture,
                            &sink) == XLINK_NO_SPACE &&
          used == sizeof(input));
    CHECK(xlink_stream_encode(XLINK_STREAM_COBS, packet, sizeof(packet), frame,
                              sizeof(frame), &len) == XLINK_OK);
    CHECK(xlink_stream_feed(&rx, 1, frame, len, &used, capture, &sink) ==
              XLINK_OK &&
          sink.calls == 1);
    CHECK(xlink_stream_init(&rx, XLINK_STREAM_LENGTH, pool, sizeof(pool), 12) ==
          XLINK_OK);
    const uint8_t bad[] = {13, 0, 1};
    CHECK(xlink_stream_feed(&rx, 1, bad, sizeof(bad), &used, capture, &sink) ==
              XLINK_CORRUPT &&
          used == 2);
    CHECK(xlink_stream_feed(&rx, 1, frame, len, &used, capture, &sink) ==
              XLINK_CORRUPT &&
          used == 0);
    return 0;
}

typedef struct {
    xlink_reassembly_t rx;
    sink_t sink;
    uint32_t now;
    size_t packets;
    bool busy;
} record_link_t;

static xlink_status_t tiny_att_write(void* context, uint32_t next,
                                     const uint8_t* frame, size_t size,
                                     uint8_t priority) {
    record_link_t* link = context;
    if (link->busy) {
        return XLINK_BUSY;
    }
    if (next != 17 || priority != 4 || size > 20) {
        return XLINK_INVALID;
    }
    link->packets++;
    return xlink_record_input(&link->rx, link->now, 9, frame, size, capture,
                              &link->sink);
}

static int record_channel(void) {
    uint8_t arena[80], tx_buf[80], frame[20], packet[72];
    memset(packet, 0xac, sizeof(packet));
    xlink_reassembly_slot_t slots[1];
    record_link_t link = {0};
    CHECK(xlink_reassembly_init(&link.rx, 20, 80, slots, 1, arena,
                                sizeof(arena), 50) == XLINK_OK);
    xlink_record_tx_t tx;
    CHECK(xlink_record_tx_init(&tx, tx_buf, sizeof(tx_buf), frame,
                               sizeof(frame), tiny_att_write,
                               &link) == XLINK_OK);
#if XLINK_HAS_FRAGMENTATION
    CHECK(xlink_record_send(&tx, 17, packet, sizeof(packet), 4) == XLINK_OK);
    link.busy = true;
    CHECK(xlink_record_flush(&tx, 8) == XLINK_BUSY && link.packets == 0 &&
          tx.offset == 0);
    link.busy = false;
    CHECK(xlink_record_flush(&tx, 2) == XLINK_OK && link.packets == 2 &&
          !link.sink.calls);
    CHECK(xlink_record_flush(&tx, 3) == XLINK_OK && link.packets == 5 &&
          link.sink.calls == 1);
    CHECK(link.sink.neighbor == 9 && link.sink.len == sizeof(packet) &&
          !memcmp(link.sink.data, packet, sizeof(packet)));
#else
    CHECK(xlink_record_send(&tx, 17, packet, sizeof(packet), 4) ==
          XLINK_UNSUPPORTED);
#endif
    return 0;
}

typedef struct {
    uint32_t now;
    bool blocked;
    size_t sends;
} radio_fixture_t;

static uint32_t milliseconds(void* context) {
    return ((radio_fixture_t*)context)->now;
}

static xlink_status_t radio_write(void* context, uint32_t next,
                                  const uint8_t* packet, size_t size,
                                  uint8_t priority) {
    radio_fixture_t* fixture = context;
    if (fixture->blocked) {
        return XLINK_BUSY;
    }
    if (next != 1 || packet == NULL || size != 2 || priority != 4) {
        return XLINK_INVALID;
    }
    fixture->sends++;
    return XLINK_OK;
}

static int lora_duty(void) {
    uint8_t data[2] = {1, 2};
    radio_fixture_t fixture = {0};
    xlink_lora_t radio;
    xlink_datagram_t bearer = {
        .mtu = 8, .write = radio_write, .context = &fixture};
    CHECK(xlink_lora_init(&radio, &bearer, milliseconds, &fixture, 100) ==
          XLINK_OK);
    fixture.blocked = true;
    CHECK(xlink_lora_send(&radio, 1, data, 2, 4) == XLINK_BUSY &&
          !radio.on_air);
    fixture.blocked = false;
    CHECK(xlink_lora_send(&radio, 1, data, 2, 4) == XLINK_OK &&
          fixture.sends == 1);
    CHECK(xlink_lora_send(&radio, 1, data, 2, 4) == XLINK_BUSY);
    fixture.now = UINT32_MAX - 40U;
    CHECK(xlink_lora_complete(&radio, 1) == XLINK_OK && radio.quiet_ms == 99);
    fixture.now += 98;
    CHECK(xlink_lora_send(&radio, 1, data, 2, 4) == XLINK_BUSY);
    fixture.now++;
    CHECK(xlink_lora_send(&radio, 1, data, 2, 4) == XLINK_OK &&
          fixture.sends == 2);
    return 0;
}

static int serial_vector(void) {
    static const uint8_t data[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    static const uint8_t expected[] = {12U, '1', '2', '3',   '4',   '5', '6',
                                       '7', '8', '9', 0xb1U, 0x29U, 0};
    uint8_t bytes[32];
    size_t count;
    CHECK(xlink_stream_encode(XLINK_STREAM_COBS, data, sizeof(data), bytes,
                              sizeof(bytes), &count) == XLINK_OK);
    CHECK(count == sizeof(expected) &&
          !memcmp(bytes, expected, sizeof(expected)));
    return 0;
}

int main(void) {
    CHECK(lora_duty() == 0);
    CHECK(record_channel() == 0);
    CHECK(serial_vector() == 0);
    CHECK(bus_check(8, 19) == 0);
    CHECK(bus_check(64, 7) == 0);
    CHECK(bus_check(64, 98) == 0);
    CHECK(bus_check(8, 5) == 0);
    CHECK(interleaved_can() == 0);
    CHECK(half_duplex() == 0);
    CHECK(datagram_and_spi() == 0);
    CHECK(stream_limits() == 0);
    CHECK(stream_roundtrip(XLINK_STREAM_COBS) == 0);
    CHECK(stream_roundtrip(XLINK_STREAM_LENGTH) == 0);
    return 0;
}
