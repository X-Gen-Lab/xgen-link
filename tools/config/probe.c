/**
 * \file            probe.c
 * \brief           Expose production size and admission contracts to the
 * generator \author          X-Gen Lab \version         3.0.0 \date 2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/can/frame.h>
#include <xlink/bindings/uart/uart.h>
#include <xlink/bindings/udp/udp.h>
#include <xlink/codec/compact.h>
#include <xlink/codec/protected.h>
#include <xlink/transport/budget.h>
#if defined(XLINK_PROBE_SPI)
#include <xlink/bindings/spi/spi.h>
#endif

static bool number(const char* input, uint32_t* output) {
    if (!input || input[0] < '0' || input[0] > '9') {
        return false;
    }
    char* end;
    errno = 0;
    uintmax_t v = strtoumax(input, &end, 10);
    if (errno || *end || v > UINT32_MAX) {
        return false;
    }
    *output = (uint32_t)v;
    return true;
}

static bool values(char** inputs, uint32_t* parsed, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (!number(inputs[i], &parsed[i])) {
            return false;
        }
    }
    return true;
}

static int sizes(int argc, char** argv) {
    if (argc != 4) {
        return 2;
    }

    static const struct {
        const char* name;
        uint8_t kind;
    } kinds[] = {
        {"sample", XLINK_CANONICAL_SAMPLE},
        {"event", XLINK_CANONICAL_EVENT},
        {"request", XLINK_CANONICAL_REQUEST},
        {"response", XLINK_CANONICAL_RESPONSE},
        {"ack", XLINK_CANONICAL_ACK},
        {"stream", XLINK_CANONICAL_STREAM},
        {"stream_feedback", XLINK_CANONICAL_STREAM},
    };

    uint8_t kind = 0;
    for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i) {
        if (!strcmp(argv[1], kinds[i].name)) {
            kind = kinds[i].kind;
            break;
        }
    }
    uint32_t v[2];
    if (!kind || !values(argv + 2, v, 2) || v[0] > UINT16_MAX || v[1] > 2U) {
        return 2;
    }
    size_t bytes;
    if (xlink_canonical_size(kind, (uint16_t)v[0], &bytes) != XLINK_OK) {
        return 2;
    }
    if (v[1]) {
        bytes += XLINK_PROTECTED_OVERHEAD;
        if (v[1] == 2U) {
            bytes += XLINK_PROTECTED_STAMP_OVERHEAD;
        }
    }
    printf("%zu\n", bytes);
    return 0;
}

static int media(int argc, char** argv) {
    uint32_t record;
    if (argc != 3 || !number(argv[2], &record) || !record ||
        record > UINT16_MAX) {
        return 2;
    }
    if (!strcmp(argv[1], "compact")) {
        if (record != XLINK_COMPACT_PAYLOAD_SIZE) {
            return 2;
        }
        printf("%u\n", XLINK_COMPACT_RECORD_SIZE);
        return 0;
    }
    if (!strcmp(argv[1], "uart") || !strcmp(argv[1], "rs485")) {
        size_t max;
        if (xlink_uart_capacity((uint16_t)record, &max) != XLINK_OK) {
            return 2;
        }
        printf("%zu\n", max);
        return 0;
    }
    if (!strcmp(argv[1], "ipc")) {
        printf("%" PRIu32 "\n", record);
        return 0;
    }
    if (!strcmp(argv[1], "udp")) {
        if (record > XLINK_UDP_MAX_DATAGRAM) {
            return 2;
        }
        printf("%" PRIu32 "\n", record);
        return 0;
    }
#if defined(XLINK_PROBE_SPI)
    if (!strcmp(argv[1], "spi")) {
        size_t bytes;
        if (xlink_spi_capacity((uint16_t)record, &bytes) != XLINK_OK) {
            return 2;
        }
        printf("%zu\n", bytes);
        return 0;
    }
#endif
    uint8_t mtu;
    if (!strcmp(argv[1], "can_classic")) {
        mtu = XLINK_TRANSPORT_CLASSIC_MTU;
    } else if (!strcmp(argv[1], "can_fd")) {
        mtu = XLINK_TRANSPORT_FD_MTU;
    } else {
        return 2;
    }
    uint8_t* data = calloc(record, 1);
    if (!data) {
        return 2;
    }
    unsigned frames = 0;
    for (uint16_t offset = 0; offset < record;) {
        uint8_t frame[XLINK_TRANSPORT_FD_MTU], size;
        uint16_t next;
        xlink_status_t status = xlink_transport_segment_encode(
            mtu, 0, data, (uint16_t)record, offset, frame, mtu, &size, &next);
        if (status != XLINK_OK || next <= offset) {
            free(data);
            return 2;
        }
        ++frames;
        offset = next;
    }
    free(data);
    printf("%u\n", frames);
    return 0;
}

static int admit(int argc, char** argv) {
    uint32_t v[8];
    if (argc < 9 || (argc - 9) % 4 || !values(argv + 1, v, 8) ||
        v[3] > UINT16_MAX || v[4] > UINT16_MAX) {
        return 2;
    }
    size_t count = (size_t)(argc - 9) / 4U;
    xlink_transport_interference_t higher[255];
    if (count > sizeof(higher) / sizeof(*higher)) {
        return 2;
    }
    for (size_t i = 0; i < count; ++i) {
        uint32_t item[4];
        if (!values(argv + 9 + i * 4U, item, 4) || item[3] > UINT16_MAX) {
            return 2;
        }
        higher[i] =
            (xlink_transport_interference_t){.cost_us = item[0],
                                             .period_us = item[1],
                                             .jitter_us = item[2],
                                             .burst = (uint16_t)item[3]};
    }
    const xlink_transport_demand_t demand = {.period_us = v[0],
                                             .deadline_us = v[1],
                                             .frame_us = v[2],
                                             .frame_count = (uint16_t)v[3]};
    const xlink_transport_bounds_t bounds = {.committed_frames = (uint16_t)v[4],
                                             .lower_frame_us = v[5],
                                             .carry_in_us = v[6],
                                             .other_us = v[7]};
    xlink_transport_response_t response = {0};
    xlink_status_t status =
        xlink_transport_admit(&demand, &bounds, higher, count, &response);
    printf("%d %" PRIu32 " %" PRIu32 "\n", (int)status, response.channel_us,
           response.total_us);
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 2) {
        if (!strcmp(argv[1], "size")) {
            return sizes(argc - 1, argv + 1);
        }
        if (!strcmp(argv[1], "media")) {
            return media(argc - 1, argv + 1);
        }
        if (!strcmp(argv[1], "admit")) {
            return admit(argc - 1, argv + 1);
        }
    }
    return 2;
}
