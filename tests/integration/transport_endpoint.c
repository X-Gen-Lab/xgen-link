/**
 * \file            transport_endpoint.c
 * \brief           Production endpoint checks against M1 records
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "transport_peer.h"

#include <stdio.h>

#define VERIFY(x)                                                              \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x);            \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static int digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

static int admissions(void) {
    test_peer_t tx = {0}, rx = {0};
    const xlink_transport_freshness_t timing = {.lifespan_us = 1000,
                                                .age_at_first_us = 600};
    VERIFY(test_peer_init(&tx, &test_schemas[1], XLINK_TRANSPORT_COMPACT, true,
                          &timing) == XLINK_OK);
    VERIFY(test_peer_init(&rx, &test_schemas[1], XLINK_TRANSPORT_COMPACT, false,
                          &timing) == XLINK_OK);
    const xlink_kernel_config_t* partitions[] = {&tx.config, &rx.config};
    VERIFY(xlink_kernel_check_partition(partitions, 2) == XLINK_OK);
    partitions[1] = &tx.config;
    VERIFY(xlink_kernel_check_partition(partitions, 2) == XLINK_DUPLICATE);
    xlink_transport_map_t maps[] = {rx.map, rx.map};
    xlink_transport_rx_lane_t other = rx.lane;
    other.can_id ^= UINT32_C(1) << 26U;
    maps[1].lane = &other;
    xlink_transport_endpoint_t other_port = {0};
    VERIFY(xlink_transport_endpoint_init(&other_port, &rx.kernel, 23, maps,
                                         2) == XLINK_DUPLICATE);
    maps[0].requirements = 0;
    VERIFY(xlink_transport_endpoint_init(&other_port, &rx.kernel, 23, maps,
                                         1) == XLINK_DENIED);
    maps[0].requirements =
        XLINK_TRANSPORT_TRUSTED_LINK | XLINK_TRANSPORT_REQUIRE_AUTH;
    VERIFY(xlink_transport_endpoint_init(&other_port, &rx.kernel, 23, maps,
                                         1) == XLINK_UNSUPPORTED);
    maps[0].requirements =
        XLINK_TRANSPORT_TRUSTED_LINK | XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK;
    VERIFY(xlink_transport_endpoint_init(&other_port, &rx.kernel, 23, maps,
                                         1) == XLINK_UNSUPPORTED);
    maps[0] = rx.map;
    maps[0].freshness = NULL;
    VERIFY(xlink_transport_endpoint_init(&other_port, &rx.kernel, 23, maps,
                                         1) == XLINK_DENIED);
    xlink_kernel_message_t msg;
    xlink_kernel_rpc_t rpc;
    uint8_t wire[8];
    uint64_t expiry = 1000;
    msg = test_message(&tx.flow, &rpc, tx.copy);
    msg.expires_us = &expiry;
    uint16_t n = 123;
    VERIFY(xlink_kernel_submit(&rx.kernel, rx.flow.id, &msg) == XLINK_DENIED);
    VERIFY(xlink_kernel_ingress(&tx.kernel, tx.flow.id, &msg, 100) ==
           XLINK_DENIED);
    VERIFY(xlink_kernel_submit(&tx.kernel, tx.flow.id, &msg) == XLINK_DENIED);
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 10, &msg,
                                           0, 100, wire, 8,
                                           &n) == XLINK_DENIED &&
           n == 123);
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 11, &msg,
                                           0, 1000, wire, 8,
                                           &n) == XLINK_TIMEOUT);
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 11, &msg,
                                           1, 100, wire, 8,
                                           &n) == XLINK_UNSUPPORTED);
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 11, &msg,
                                           0, 100, wire, 8, &n) == XLINK_OK &&
           n == 8);
    const uint8_t known[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    VERIFY(!memcmp(wire, known, 8));
    xlink_transport_rx_record_t record = {.lane = &rx.lane,
                                          .interface_id = 23,
                                          .generation = 10,
                                          .started_us = 100,
                                          .deadline_us = 2000,
                                          .data = wire,
                                          .size = 8};
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_DENIED);
    record.generation = 11;
    record.lane = &other;
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) ==
           XLINK_NOT_FOUND);
    other.can_id = rx.lane.can_id;
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_DENIED);
    record.lane = &rx.lane;
    record.interface_id = 24;
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_DENIED);
    record.interface_id = 23;
    rx.now = 99;
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_DENIED);
    rx.now = 500;
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_TIMEOUT);
    record.started_us = 110;
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_OK &&
           rx.expiry == 510);
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) ==
           XLINK_DUPLICATE);
    size_t work = 0;
    rx.now = 510;
    VERIFY(xlink_kernel_step(&rx.kernel, 1, &work) == XLINK_OK && work == 1 &&
           !rx.calls);
    VERIFY(xlink_kernel_quiesce(&rx.kernel, 0x101, 7) == XLINK_OK);
    VERIFY(xlink_kernel_step(&rx.kernel, 1, &work) == XLINK_OK && work == 1);
    VERIFY(xlink_kernel_unbind(&rx.kernel, 0x101, 7) == XLINK_OK);
    VERIFY(xlink_kernel_bind(&rx.kernel, 0x101, 8) == XLINK_OK);
    VERIFY(xlink_transport_compact_accept(&rx.port, &record) == XLINK_DENIED &&
           !rx.calls);
    return 0;
}

static int maximum_canonical_record(void) {
    /* The independent two-byte M1 REQUEST vector occupies 71 bytes. The CAN
     * binding must account for the 69 remaining bytes before narrowing. */
    const uint16_t sizes[] = {UINT16_MAX - 69U, UINT16_MAX - 68U, UINT16_MAX};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        test_schema_t schema = test_schemas[4];
        schema.size = sizes[i];
        test_peer_t tx = {0};
        VERIFY(test_peer_init(&tx, &schema, XLINK_TRANSPORT_SEGMENT_FD, true,
                              NULL) == XLINK_NO_SPACE);
        VERIFY(tx.kernel.config == &tx.config);
        tx.lane.max_record = UINT16_MAX;
        xlink_transport_endpoint_t port = {.interface_id = 99};
        xlink_status_t result =
            xlink_transport_endpoint_init(&port, &tx.kernel, 23, &tx.map, 1);
        if (i == 0) {
            VERIFY(result == XLINK_OK && port.kernel == &tx.kernel &&
                   port.interface_id == 23 && port.count == 1);
        } else {
            VERIFY(result == XLINK_NO_SPACE && port.kernel == NULL &&
                   port.maps == NULL && port.interface_id == 99 &&
                   port.count == 0);
        }
    }
    return 0;
}

/* Both ends retain their own binding leases. Stop either identity after a
 * real REQUEST reaches a local slot and before the eventual callback. */
static int timed_canonical_stop(bool stop_source) {
    const xlink_transport_freshness_t timing = {.lifespan_us = 500,
                                                .age_at_first_us = 200};
    test_peer_t tx = {0}, rx = {0};
    VERIFY(test_peer_init(&tx, &test_schemas[4], XLINK_TRANSPORT_SEGMENT_FD,
                          true, &timing) == XLINK_OK);
    VERIFY(test_peer_init(&rx, &test_schemas[4], XLINK_TRANSPORT_SEGMENT_FD,
                          false, &timing) == XLINK_OK);
    uint8_t wire[80];
    xlink_kernel_rpc_t rpc;
    xlink_kernel_message_t m = test_message(&tx.flow, &rpc, tx.copy);
    uint64_t expires = 5000;
    m.expires_us = &expires;
    uint16_t written;
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 11, &m, 1,
                                           10, wire, sizeof(wire),
                                           &written) == XLINK_OK);
    xlink_transport_rx_record_t r = {.lane = &rx.lane,
                                     .interface_id = 23,
                                     .generation = 11,
                                     .started_us = 1000,
                                     .deadline_us = 2000,
                                     .data = wire,
                                     .size = written};
    rx.now = 1300;
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_TIMEOUT);
    r.started_us = 1100;
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_OK &&
           rx.expiry == 1400);
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_BUSY);
    rx.now = 1400;
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_TIMEOUT);
    size_t work;
    VERIFY(xlink_kernel_step(&rx.kernel, 1, &work) == XLINK_OK && work == 1 &&
           !rx.calls);
    r.started_us = 1350;
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_OK);
    uint16_t retiring = stop_source ? 0x101U : 0x102U;
    uint64_t generation = stop_source ? 7U : 9U;
    VERIFY(xlink_kernel_quiesce(&rx.kernel, retiring, generation) == XLINK_OK);
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_BUSY);
    VERIFY(xlink_kernel_step(&rx.kernel, 3, &work) == XLINK_OK && work == 2 &&
           !rx.calls);
    VERIFY(xlink_kernel_unbind(&rx.kernel, retiring, generation) == XLINK_OK);
    VERIFY(xlink_kernel_bind(&rx.kernel, retiring, generation + 1U) ==
           XLINK_OK);
    VERIFY(xlink_transport_endpoint_accept(&rx.port, &r) == XLINK_DENIED);
    VERIFY(xlink_kernel_quiesce(&tx.kernel, retiring, generation) == XLINK_OK);
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 11, &m, 1,
                                           20, wire, sizeof(wire),
                                           &written) == XLINK_BUSY);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 1) {
        VERIFY(admissions() == 0);
        VERIFY(maximum_canonical_record() == 0);
        VERIFY(timed_canonical_stop(true) == 0);
        return timed_canonical_stop(false);
    }
    VERIFY(argc == 4 && strlen(argv[1]) == 1);
    int index = digit(argv[1][0]);
    VERIFY(index >= 0 && index < 6);
    uint8_t input[512], out[512];
    size_t hex = strlen(argv[2]);
    VERIFY(hex % 2 == 0 && hex / 2 <= sizeof(input));
    for (size_t i = 0; i < hex / 2; ++i) {
        int h = digit(argv[2][2 * i]), l = digit(argv[2][2 * i + 1]);
        VERIFY(h >= 0 && l >= 0);
        input[i] = (uint8_t)(16 * h + l);
    }
    test_peer_t tx = {0}, rx = {0};
    VERIFY(test_peer_init(&tx, &test_schemas[index],
                          XLINK_TRANSPORT_SEGMENT_CLASSIC, true,
                          NULL) == XLINK_OK);
    VERIFY(test_peer_init(&rx, &test_schemas[index],
                          XLINK_TRANSPORT_SEGMENT_CLASSIC, false,
                          NULL) == XLINK_OK);
    xlink_kernel_rpc_t rpc;
    xlink_kernel_message_t m = test_message(&tx.flow, &rpc, tx.copy);
    uint16_t written = 0;
    VERIFY(xlink_transport_endpoint_encode(&tx.port, tx.lane.can_id, 11, &m, 1,
                                           0, out, sizeof(out),
                                           &written) == XLINK_OK);
    for (uint16_t i = 0; i < written; ++i)
        printf("%02x", out[i]);
    putchar('\n');
    const xlink_transport_rx_record_t record = {.lane = &rx.lane,
                                                .interface_id = 23,
                                                .generation = 11,
                                                .started_us = 100,
                                                .deadline_us = 2000,
                                                .data = input,
                                                .size = (uint16_t)(hex / 2)};
    xlink_status_t status = xlink_transport_endpoint_accept(&rx.port, &record);
    const char* result = status == XLINK_OK            ? "ok"
                         : status == XLINK_CORRUPT     ? "corrupt"
                         : status == XLINK_UNSUPPORTED ? "unsupported"
                         : status == XLINK_DENIED      ? "denied"
                                                       : "other";
    VERIFY(!strcmp(result, argv[3]) && !rx.calls);
    memset(input, 0xff, hex / 2);
    size_t worked = 0;
    VERIFY(xlink_kernel_step(&rx.kernel, 1, &worked) == XLINK_OK);
    VERIFY(status == XLINK_OK ? (worked == 1 && rx.calls == 1 && rx.matched)
                              : (!worked && !rx.calls));
    return 0;
}
