/**
 * \file            interleaved.c
 * \brief           Measure two CAN lanes through one copied mailbox
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "m3_vectors.h"
#include <string.h>
#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>
#if __STDC_HOSTED__
#include <stdio.h>
#endif

#if M3_MTU == 8
#define MODE          XLINK_TRANSPORT_SEGMENT_CLASSIC
#define SAMPLE_FRAMES M3_CLASSIC_SAMPLE_FRAMES
#define REPLY_FRAMES  M3_CLASSIC_REPLY_FRAMES
#define SAMPLE_DATA   M3_CLASSIC_SAMPLE_DATA_BYTES
#define REPLY_DATA    M3_CLASSIC_REPLY_DATA_BYTES
#elif M3_MTU == 64
#define MODE          XLINK_TRANSPORT_SEGMENT_FD
#define SAMPLE_FRAMES M3_FD_SAMPLE_FRAMES
#define REPLY_FRAMES  M3_FD_REPLY_FRAMES
#define SAMPLE_DATA   M3_FD_SAMPLE_DATA_BYTES
#define REPLY_DATA    M3_FD_REPLY_DATA_BYTES
#else
#error "Choose the Classic CAN or CAN FD reference workload."
#endif

enum { REPLY = 0, SAMPLE = 1, COUNT = 2, GEN = 7, RESIDENCE_US = 12000 };

#define REPLY_ID  UINT32_C(0x10000001)
#define SAMPLE_ID UINT32_C(0x08000002)

static xlink_transport_tx_t s_tx;
static xlink_transport_rx_t s_rx;
static uint8_t s_tx_payload[sizeof(m3_reply) + sizeof(m3_sample)];
static uint8_t s_rx_payload[sizeof(m3_reply) + sizeof(m3_sample)];
static uint8_t s_frame_data[M3_MTU];
static uint8_t s_mailbox_data[M3_MTU];
static xlink_transport_frame_t s_mailbox;
static uint32_t s_now = RESIDENCE_US;

typedef struct {
    unsigned frames[COUNT], data_bytes[COUNT];
    unsigned tx_records, tx_bytes, tx_peak_records, tx_peak_bytes;
    unsigned rx_reserved[COUNT], rx_received[COUNT], rx_peak_records;
    unsigned rx_peak_reserved, rx_peak_received;
    unsigned mailbox_peak, busy, work_peak, adopted;
    uint32_t control_elapsed;
} observation_t;

static observation_t s_observed;

static void peak(unsigned* high, unsigned current) {
    if (current > *high) {
        *high = current;
    }
}

static uint64_t read_clock(void* context) {
    (void)context;
    return s_now;
}

static xlink_transport_offer_t offer(void* context,
                                     const xlink_transport_frame_t* frame,
                                     xlink_transport_ticket_t ticket) {
    (void)context;
    (void)ticket;
    if (s_mailbox.size != 0) {
        ++s_observed.busy;
        return XLINK_TRANSPORT_BUSY;
    }
    if (frame->size > sizeof(s_mailbox_data) || frame->size == 0) {
        return XLINK_TRANSPORT_FAILED;
    }
    memcpy(s_mailbox_data, frame->data, frame->size);
    s_mailbox = *frame;
    s_mailbox.data = s_mailbox_data;
    s_observed.mailbox_peak = 1;
    if (frame->data[0] & XLINK_TRANSPORT_LAST) {
        --s_observed.tx_records;
        s_observed.tx_bytes -=
            frame->can_id == REPLY_ID ? sizeof(m3_reply) : sizeof(m3_sample);
    }
    return XLINK_TRANSPORT_COPIED;
}

/* The fixture consumer adopts only these two exact known-good envelopes. */
static xlink_status_t accept_record(void* context,
                                    const xlink_transport_rx_record_t* record) {
    (void)context;
    bool sample = s_observed.adopted == 0;
    const uint8_t* expected = sample ? m3_sample : m3_reply;
    unsigned size = sample ? sizeof(m3_sample) : sizeof(m3_reply);
    if (s_observed.adopted >= COUNT ||
        record->lane->can_id != (sample ? SAMPLE_ID : REPLY_ID) ||
        record->interface_id != 1 || record->generation != GEN ||
        record->deadline_us <= s_now || record->size != size ||
        memcmp(record->data, expected, size) != 0) {
        return XLINK_CORRUPT;
    }
    if (sample) {
        s_observed.control_elapsed = s_now - RESIDENCE_US - M3_FRAME_US;
    }
    ++s_observed.adopted;
    return XLINK_OK;
}

#define TX_LANE(id_, size_)                                                    \
    {                                                                          \
        .can_id = (id_), .generation = GEN, .max_record = (size_),             \
        .max_lifetime_us = M3_LIFETIME_US, .residence_us = RESIDENCE_US,       \
        .period_us = 1000, .burst = 1, .mode = MODE, .first_transfer_id = 42   \
    }
static const xlink_transport_tx_lane_t s_tx_lanes[COUNT] = {
    TX_LANE(REPLY_ID, sizeof(m3_reply)), TX_LANE(SAMPLE_ID, sizeof(m3_sample))};
static xlink_transport_tx_slot_t s_tx_slots[COUNT] = {
    {.copy_data = s_tx_payload, .copy_capacity = sizeof(m3_reply)},
    {.copy_data = s_tx_payload + sizeof(m3_reply),
     .copy_capacity = sizeof(m3_sample)}};
static const xlink_transport_tx_config_t s_tx_config = {
    .lanes = s_tx_lanes,
    .slots = s_tx_slots,
    .count = COUNT,
    .max_active = COUNT,
    .frame_data = s_frame_data,
    .frame_capacity = sizeof(s_frame_data),
    .now = read_clock,
    .offer = offer};

#define RX_LANE(id_, chan_, size_)                                             \
    {                                                                          \
        .can_id = (id_), .peer = 17, .channel = (chan_),                       \
        .max_record = (size_), .mode = MODE, .lifetime_us = M3_LIFETIME_US,    \
        .silence_us = 100000, .residence_us = RESIDENCE_US, .rate_hz = 1000,   \
        .burst = 1, .window = 127                                              \
    }
static const xlink_transport_rx_lane_t s_rx_lanes[COUNT] = {
    RX_LANE(REPLY_ID, 3, sizeof(m3_reply)),
    RX_LANE(SAMPLE_ID, 4, sizeof(m3_sample))};
static xlink_transport_rx_slot_t s_rx_slots[COUNT] = {
    {.data = s_rx_payload, .capacity = sizeof(m3_reply)},
    {.data = s_rx_payload + sizeof(m3_reply), .capacity = sizeof(m3_sample)}};
static const xlink_transport_rx_config_t s_rx_config = {.lanes = s_rx_lanes,
                                                        .slots = s_rx_slots,
                                                        .accept = accept_record,
                                                        .interface_id = 1,
                                                        .lane_count = COUNT,
                                                        .max_active = COUNT};

static bool submit(unsigned lane, const uint8_t* data, uint16_t size) {
    xlink_transport_tx_record_t record = {.data = data,
                                          .size = size,
                                          .deadline_us = s_now + M3_LIFETIME_US,
                                          .ownership = XLINK_TRANSPORT_COPY};
    if (xlink_transport_tx_submit(&s_tx, lane, GEN, &record) != XLINK_OK) {
        return false;
    }
    ++s_observed.tx_records;
    s_observed.tx_bytes += size;
    peak(&s_observed.tx_peak_records, s_observed.tx_records);
    peak(&s_observed.tx_peak_bytes, s_observed.tx_bytes);
    return true;
}

static bool step(void) {
    size_t work;
    if (xlink_transport_tx_step(&s_tx, 1, &work) != XLINK_OK || work != 1) {
        return false;
    }
    peak(&s_observed.work_peak, (unsigned)work);
    return true;
}

static bool consume(unsigned lane) {
    if (s_mailbox.size == 0 || s_mailbox.can_id != s_rx_lanes[lane].can_id) {
        return false;
    }
    s_now += M3_FRAME_US;
    bool consumed = false;
    if (xlink_transport_rx_feed(&s_rx, &s_mailbox, s_now, &consumed) !=
            XLINK_OK ||
        !consumed) {
        return false;
    }
    observation_t* w = &s_observed;
    ++w->frames[lane];
    w->data_bytes[lane] += s_mailbox.size;
    /* These counters follow accepted frame boundaries and successful delivery.
     * The last record is still resident at the instant the consumer adopts it.
     */
    if (s_mailbox.data[0] & XLINK_TRANSPORT_FIRST) {
        w->rx_reserved[lane] = s_rx_lanes[lane].max_record;
    }
    bool last = (s_mailbox.data[0] & XLINK_TRANSPORT_LAST) != 0;
    w->rx_received[lane] = last ? w->rx_reserved[lane]
                                : w->rx_received[lane] + s_mailbox.size -
                                      XLINK_TRANSPORT_SEGMENT_HEADER;
    peak(&w->rx_peak_records, (unsigned)(w->rx_reserved[REPLY] != 0) +
                                  (w->rx_reserved[SAMPLE] != 0));
    peak(&w->rx_peak_reserved, w->rx_reserved[REPLY] + w->rx_reserved[SAMPLE]);
    peak(&w->rx_peak_received, w->rx_received[REPLY] + w->rx_received[SAMPLE]);
    if (last) {
        w->rx_reserved[lane] = 0;
        w->rx_received[lane] = 0;
    }
    s_mailbox.size = 0;
    return true;
}

/* A 16-bit MCU can validate the final segment of a 65535-byte declared
 * record with a single frame of workspace. The fixture never reserves that
 * record. */
static bool maximum_tail(void) {
    const uint8_t count = M3_MTU == 8 ? 3 : 15;
    const uint16_t offset = UINT16_MAX - count;
    s_frame_data[0] = XLINK_TRANSPORT_LAST;
    s_frame_data[1] = 42;
    s_frame_data[2] = (uint8_t)offset;
    s_frame_data[3] = (uint8_t)(offset >> 8);
    for (uint8_t i = 0; i < count; ++i) {
        s_frame_data[4U + i] = i + 1U;
    }
    xlink_transport_segment_t segment;
    return xlink_transport_segment_decode(M3_MTU, s_frame_data,
                                          M3_MTU == 8 ? 7 : 20, UINT16_MAX,
                                          &segment) == XLINK_OK &&
           segment.offset == offset && segment.size == count && segment.last &&
           segment.data[count - 1U] == count;
}

int main(void) {
    const xlink_transport_barrier_t proof = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    size_t work;
    if (!maximum_tail() ||
        xlink_transport_rx_init(&s_rx, &s_rx_config) != XLINK_OK ||
        xlink_transport_rx_bind(&s_rx, REPLY_ID, GEN, &proof, s_now) !=
            XLINK_OK ||
        xlink_transport_rx_bind(&s_rx, SAMPLE_ID, GEN, &proof, s_now) !=
            XLINK_OK ||
        xlink_transport_tx_init(&s_tx, &s_tx_config) != XLINK_OK ||
        !submit(REPLY, m3_reply, sizeof(m3_reply)) ||
        xlink_transport_tx_step(&s_tx, 0, &work) != XLINK_OK || work != 0) {
        return 1;
    }
    /* The second offer hits the occupied driver mailbox. After its first frame
     * leaves, the next boundary admits the newly released control record. */
    if (!step() || !step() || s_observed.busy != 1 || !consume(REPLY) ||
        !submit(SAMPLE, m3_sample, sizeof(m3_sample)) ||
        xlink_transport_tx_writable(&s_tx, REPLY, GEN) != XLINK_OK) {
        return 2;
    }
    for (unsigned i = 0; i < SAMPLE_FRAMES + REPLY_FRAMES - 1; ++i) {
        if (!step() || !consume(i < SAMPLE_FRAMES ? SAMPLE : REPLY)) {
            return 3;
        }
    }
    const observation_t* w = &s_observed;
    if (w->adopted != COUNT || w->frames[REPLY] != REPLY_FRAMES ||
        w->frames[SAMPLE] != SAMPLE_FRAMES ||
        w->data_bytes[REPLY] != REPLY_DATA ||
        w->data_bytes[SAMPLE] != SAMPLE_DATA || w->tx_records != 0 ||
        w->tx_bytes != 0 || w->tx_peak_records != M3_PEAK_SLOTS ||
        w->rx_peak_records != M3_PEAK_SLOTS ||
        w->tx_peak_bytes != M3_PEAK_BYTES ||
        w->rx_peak_reserved != M3_PEAK_BYTES ||
        w->rx_peak_received != (M3_MTU == 8
                                    ? sizeof(m3_reply)
                                    : M3_MTU - XLINK_TRANSPORT_SEGMENT_HEADER +
                                          sizeof(m3_sample)) ||
        w->mailbox_peak != 1 || w->work_peak != 1 ||
        w->control_elapsed != SAMPLE_FRAMES * M3_FRAME_US ||
        (M3_MTU == 8 && w->control_elapsed != M3_CONTROL_US)) {
        return 4;
    }
    for (unsigned i = 0; i < COUNT; ++i) {
        if (xlink_transport_rx_close(&s_rx, s_rx_lanes[i].can_id, GEN) !=
                XLINK_OK ||
            xlink_transport_tx_stop(&s_tx, i, GEN) != XLINK_OK ||
            !xlink_transport_tx_drained(&s_tx, i)) {
            return 5;
        }
    }
    if (xlink_transport_rx_deinit(&s_rx) != XLINK_OK ||
        xlink_transport_tx_deinit(&s_tx) != XLINK_OK) {
        return 6;
    }
#if __STDC_HOSTED__
    printf("{\"sample_frames\":%u,\"reply_frames\":%u,\"sample_data_bytes\":%u,"
           "\"reply_data_bytes\":%u,"
           "\"tx_peak_count\":%u,\"tx_peak_bytes\":%u,\"rx_peak_count\":%u,"
           "\"rx_peak_reserved_bytes\":%u,"
           "\"rx_peak_received_bytes\":%u,\"mailbox_peak_frames\":%u,\"mailbox_"
           "data_capacity\":%u,"
           "\"busy_offers\":%u,\"work_peak_per_step\":%u,\"control_"
           "boundaries\":%u",
           w->frames[SAMPLE], w->frames[REPLY], w->data_bytes[SAMPLE],
           w->data_bytes[REPLY], w->tx_peak_records, w->tx_peak_bytes,
           w->rx_peak_records, w->rx_peak_reserved, w->rx_peak_received,
           w->mailbox_peak, (unsigned)sizeof(s_mailbox_data), w->busy,
           w->work_peak, w->frames[SAMPLE]);
    if (M3_MTU == 8) {
        printf(",\"control_latency_us\":%lu",
               (unsigned long)w->control_elapsed);
    }
    puts("}");
#endif
    return 0;
}
