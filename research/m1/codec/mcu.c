/**
 * \file            mcu.c
 * \brief           Target execution of two reference motion samples
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "codec.h"

#ifndef M1_MCU_COMPACT
#error "Select M1_MCU_COMPACT=0 (Canonical) or 1 (Compact)."
#endif

static const m1_binding binding = {.id = {.domain = 1,
                                          .source = 0x101,
                                          .destination = 0x102,
                                          .source_endpoint = 0x40,
                                          .destination_endpoint = 0x41,
                                          .kind = M1_SAMPLE,
                                          .traffic_class = 1,
                                          .source_generation = 7,
                                          .target_generation = 9,
                                          .flow = 70001,
                                          .schema = 1},
                                   .payload_size = 4};
static const uint8_t payload[] = {0x85, 0xff, 0x2d, 0x00};
static m1_message message;
static volatile m1_result last_result;
#if M1_MCU_COMPACT
static const m1_channel channel = {
    .key = 0x123, .max_advance = 1024, .priority = 2, .active = 1};
static m1_frame frame;
#else
static uint8_t pdu[46];
#endif

/* Measured from function entry to return, including the final observation.
 * Keep a real return address for target instrumentation under -Os. */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
m1_result
m1_decode_trial(void) {
#if M1_MCU_COMPACT
    last_result =
        m1_compact_decode(&binding, &channel, frame.identifier, 1, frame.data,
                          sizeof(frame.data), NULL, &message);
#else
    last_result = m1_decode(&binding, pdu, sizeof(pdu), sizeof(pdu), &message);
#endif
    return last_result;
}

int main(void) {
    for (uint8_t trial = 0; trial < 2; ++trial) {
        uint32_t sequence = trial == 0 ? UINT32_C(0x01020304) : UINT32_MAX;
        message.id = binding.id;
        message.sequence = sequence;
        message.payload_size = sizeof(payload);
        message.payload = payload;
#if M1_MCU_COMPACT
        if (m1_compact_encode(&binding, &channel, &message, &frame) != M1_OK ||
            frame.identifier != UINT32_C(0x08000123)) {
            return 1;
        }
#else
        size_t written = 0;
        if (m1_encode(&binding, &message, sizeof(pdu), pdu, sizeof(pdu),
                      &written) != M1_OK ||
            written != sizeof(pdu)) {
            return 1;
        }
#endif
        if (m1_decode_trial() != M1_OK || message.sequence != sequence ||
            message.id.flow != binding.id.flow || message.payload_size != 4 ||
            message.payload[0] != 0x85 || message.payload[1] != 0xff ||
            message.payload[2] != 0x2d || message.payload[3] != 0) {
            return 2;
        }
        /* A failure may not publish even a partial replacement descriptor. */
        message.sequence = 1234;
#if M1_MCU_COMPACT
        frame.identifier ^= 1;
        if (m1_decode_trial() != M1_MAPPING) {
            return 3;
        }
#else
        pdu[sizeof(pdu) - 1] ^= 1;
        if (m1_decode_trial() != M1_CRC) {
            return 3;
        }
#endif
        if (message.sequence != 1234) {
            return 4;
        }
    }
    return 0;
}
