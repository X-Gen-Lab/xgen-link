/**
 * \file            wire_fuzz.c
 * \brief           Coverage-guided validation of packet and stream boundaries
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/wire.h>

#define FUZZ_MTU 2048U

/* A successful view must re-encode to the complete original bytes,
 * including optional extensions, payload and authenticated envelope. */
static xlink_status_t inspect(void* context, uint32_t neighbor,
                              const uint8_t* bytes, size_t size) {
    (void)context;
    (void)neighbor;
    xlink_msg_t message;
    xlink_status_t status = xlink_wire_decode(bytes, size, &message);
    if (status == XLINK_OK) {
        uint8_t encoded[FUZZ_MTU];
        size_t length;
        if (xlink_wire_encode(&message, encoded, sizeof(encoded), &length) !=
                XLINK_OK ||
            length != size || memcmp(encoded, bytes, size) != 0) {
            abort();
        }
    }
    return status;
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0U || size > FUZZ_MTU) {
        return 0;
    }
    (void)inspect(NULL, 0U, data, size);
    for (unsigned i = 0U; i < 2U; ++i) {
        xlink_stream_kind_t kind =
            i == 0U ? XLINK_STREAM_COBS : XLINK_STREAM_LENGTH;
        uint8_t workspace[FUZZ_MTU + FUZZ_MTU / 254U + 8U];
        xlink_stream_rx_t input;
        if (xlink_stream_init(&input, kind, workspace, sizeof(workspace),
                              FUZZ_MTU) != XLINK_OK) {
            abort();
        }
        size_t position = 0U;
        while (position < size) {
            size_t part = 1U + (data[position] & 31U);
            if (part > size - position) {
                part = size - position;
            }
            size_t used = 0U;
            (void)xlink_stream_feed(&input, 1U, data + position, part, &used,
                                    inspect, NULL);
            if (used > part) {
                abort();
            }
            if (used == 0U) {
                break;
            }
            position += used;
        }
    }
    return 0;
}
