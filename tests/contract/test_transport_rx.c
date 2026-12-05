/**
 * \file            test_transport_rx.c
 * \brief           Exercise hop assembly, backpressure and lane lifetime
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/can/rx.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);         \
            abort();                                                           \
        }                                                                      \
    } while (0)

enum {
    HIGH = 0x08000002,
    LOW = 0x10000001,
    IFACE = 3,
    PEER = 17,
    GENERATION = 7
};

static const uint8_t head[] = {1, 42, 9, 0, 1, 2, 3, 4};
static const uint8_t middle[] = {0, 42, 4, 0, 5, 6, 7, 8};
static const uint8_t tail[] = {2, 42, 8, 0, 9};
static const uint8_t complete[] = {3, 42, 2, 0, 'X', 'Y'};

typedef struct {
    uint8_t bytes[80];
    size_t size;
    uint32_t can_id;
    uint64_t generation;
    uint64_t started;
    uint64_t deadline;
} receipt_t;

typedef struct {
    xlink_transport_rx_t rx;
    xlink_transport_rx_lane_t lanes[2];
    xlink_transport_rx_slot_t slots[2];
    xlink_transport_rx_config_t config;
    uint8_t storage[2][80];
    receipt_t seen[8];
    size_t attempts;
    size_t accepted;
    xlink_status_t response;
    uint8_t flags;
} fixture_t;

static xlink_status_t accept_record(void* context,
                                    const xlink_transport_rx_record_t* record) {
    fixture_t* f = context;
    CHECK(f->attempts < sizeof(f->seen) / sizeof(f->seen[0]));
    CHECK(record->interface_id == IFACE && record->lane->peer == PEER);
    receipt_t* out = &f->seen[f->attempts++];
    CHECK(record->size <= sizeof(out->bytes));
    memcpy(out->bytes, record->data, record->size);
    out->size = record->size;
    out->generation = record->generation;
    out->can_id = record->lane->can_id;
    out->started = record->started_us;
    out->deadline = record->deadline_us;
    if (f->response == XLINK_OK) {
        ++f->accepted;
    }
    return f->response;
}

static const xlink_transport_barrier_t isolated = {
    .both_closed = true,
    .queues_drained = true,
    .mapping_confirmed = true,
};

static void configure(fixture_t* f, bool fd, uint8_t max_active) {
    *f = (fixture_t){0};
    f->flags = XLINK_TRANSPORT_EXTENDED | (fd ? XLINK_TRANSPORT_FD : 0);
    f->config = (xlink_transport_rx_config_t){.interface_id = IFACE,
                                              .lanes = f->lanes,
                                              .slots = f->slots,
                                              .lane_count = 2,
                                              .max_active = max_active,
                                              .accept = accept_record,
                                              .context = f};
    for (unsigned i = 0; i < 2; ++i) {
        f->lanes[i] = (xlink_transport_rx_lane_t){
            .can_id = i ? HIGH : LOW,
            .channel = (uint16_t)(i + 1U),
            .peer = PEER,
            .mode = fd ? XLINK_TRANSPORT_SEGMENT_FD
                       : XLINK_TRANSPORT_SEGMENT_CLASSIC,
            .max_record = sizeof(f->storage[i]),
            .lifetime_us = 10,
            .silence_us = 100,
            .residence_us = 2,
            .rate_hz = 1000,
            .burst = 1,
            .window = 5};
        f->slots[i] = (xlink_transport_rx_slot_t){
            .data = f->storage[i], .capacity = sizeof(f->storage[i])};
    }
}

static void setup(fixture_t* f, bool fd, uint8_t max_active) {
    configure(f, fd, max_active);
    CHECK(xlink_transport_rx_init(&f->rx, &f->config) == XLINK_OK);
    CHECK(xlink_transport_rx_bind(&f->rx, LOW, GENERATION, &isolated, 2) ==
          XLINK_OK);
    CHECK(xlink_transport_rx_bind(&f->rx, HIGH, GENERATION, &isolated, 2) ==
          XLINK_OK);
}

static xlink_status_t input(fixture_t* f, uint32_t id, const uint8_t* data,
                            uint8_t size, uint8_t flags, uint64_t now,
                            bool* consumed) {
    const xlink_transport_frame_t frame = {
        .can_id = id, .flags = flags, .data = data, .size = size};
    return xlink_transport_rx_feed(&f->rx, &frame, now, consumed);
}

static void feed(fixture_t* f, uint32_t id, const uint8_t* data, uint8_t size,
                 uint64_t now, xlink_status_t expect, bool used) {
    bool consumed = !used;
    CHECK(input(f, id, data, size, f->flags, now, &consumed) == expect);
    CHECK(consumed == used);
}

static void original_deadline_with_upper_backpressure(void) {
    fixture_t f;
    setup(&f, false, 2);
    f.response = XLINK_BUSY;
    feed(&f, LOW, head, sizeof(head), 10, XLINK_OK, true);
    feed(&f, LOW, head, sizeof(head), 12, XLINK_DUPLICATE, true);
    feed(&f, LOW, middle, sizeof(middle), 13, XLINK_OK, true);
    feed(&f, LOW, middle, sizeof(middle), 14, XLINK_DUPLICATE, true);
    feed(&f, LOW, tail, sizeof(tail), 16, XLINK_BUSY, true);
    CHECK(f.attempts == 1 && f.accepted == 0);
    feed(&f, LOW, tail, sizeof(tail), 17, XLINK_DUPLICATE, true);
    CHECK(f.attempts == 1);
    CHECK(xlink_transport_rx_service(&f.rx, LOW, 19) == XLINK_BUSY);
    CHECK(f.attempts == 2);
    for (size_t i = 0; i < f.attempts; ++i) {
        CHECK(f.seen[i].can_id == LOW && f.seen[i].started == 10 &&
              f.seen[i].deadline == 20);
        CHECK(f.seen[i].generation == GENERATION && f.seen[i].size == 9);
        for (unsigned j = 0; j < 9; ++j) {
            CHECK(f.seen[i].bytes[j] == j + 1U);
        }
    }
    f.response = XLINK_OK;
    CHECK(xlink_transport_rx_service(&f.rx, LOW, 20) == XLINK_TIMEOUT);
    CHECK(f.attempts == 2 && f.accepted == 0);
    feed(&f, LOW, head, sizeof(head), 21, XLINK_DUPLICATE, true);
    uint8_t newer[] = {3, 43, 1, 0, 0x6a};
    f.response = XLINK_BUSY;
    feed(&f, LOW, newer, sizeof(newer), 22, XLINK_BUSY, true);
    newer[4] = 0;
    f.response = XLINK_OK;
    CHECK(xlink_transport_rx_service(&f.rx, LOW, 31) == XLINK_OK);
    CHECK(f.attempts == 4 && f.accepted == 1 && f.seen[3].bytes[0] == 0x6a);
    CHECK(f.seen[3].started == 22 && f.seen[3].deadline == 32);
}

static void independent_lanes_and_lost_prefix(void) {
    fixture_t f;
    setup(&f, false, 2);
    feed(&f, LOW + 1U, head, sizeof(head), 10, XLINK_NOT_FOUND, false);
    feed(&f, LOW, middle, sizeof(middle), 10, XLINK_NOT_FOUND, true);
    feed(&f, LOW, head, sizeof(head), 10, XLINK_OK, true);
    feed(&f, HIGH, complete, sizeof(complete), 11, XLINK_OK, true);
    feed(&f, LOW, middle, sizeof(middle), 12, XLINK_OK, true);
    feed(&f, LOW, tail, sizeof(tail), 13, XLINK_OK, true);
    CHECK(f.accepted == 2 && f.seen[0].can_id == HIGH &&
          f.seen[1].can_id == LOW);
    CHECK(f.seen[0].bytes[0] == 'X' && f.seen[0].bytes[1] == 'Y' &&
          f.seen[1].size == 9);

    uint8_t first[sizeof(head)];
    memcpy(first, head, sizeof(head));
    first[1]++;
    feed(&f, LOW, first, sizeof(first), 14, XLINK_OK, true);
    uint8_t skipped[sizeof(tail)];
    memcpy(skipped, tail, sizeof(tail));
    skipped[1]++;
    feed(&f, LOW, skipped, sizeof(skipped), 15, XLINK_CORRUPT, true);
    feed(&f, LOW, skipped, sizeof(skipped), 16, XLINK_NOT_FOUND, true);
    first[1]++;
    feed(&f, LOW, first, sizeof(first), 17, XLINK_OK, true);
    first[5] ^= 1;
    feed(&f, LOW, first, sizeof(first), 18, XLINK_CORRUPT, true);
    CHECK(f.accepted == 2);
}

static void exhausted_context_does_not_consume_input(void) {
    fixture_t f;
    setup(&f, false, 1);
    feed(&f, LOW, head, sizeof(head), 10, XLINK_OK, true);
    feed(&f, HIGH, complete, sizeof(complete), 11, XLINK_BUSY, false);
    CHECK(xlink_transport_rx_service(&f.rx, LOW, 20) == XLINK_TIMEOUT);
    feed(&f, HIGH, complete, sizeof(complete), 20, XLINK_OK, true);
    CHECK(f.accepted == 1 && f.seen[0].can_id == HIGH);
    feed(&f, LOW, middle, sizeof(middle), 21, XLINK_NOT_FOUND, true);
}

static void fd_geometry_and_invalid_formats(void) {
    fixture_t f;
    setup(&f, true, 2);
    uint8_t physical[64] = {3, 42, 9, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    const uint8_t illegal_lengths[] = {3, 4, 8, 12, 13, 15, 17, 20, 64};
    bool consumed;
    for (size_t i = 0; i < sizeof(illegal_lengths); ++i) {
        CHECK(input(&f, HIGH, physical, illegal_lengths[i], f.flags, 10,
                    &consumed) != XLINK_OK);
    }
    const uint8_t bad_flags[] = {
        0, XLINK_TRANSPORT_EXTENDED, XLINK_TRANSPORT_FD,
        f.flags | XLINK_TRANSPORT_RTR, f.flags | XLINK_TRANSPORT_ERROR};
    for (size_t i = 0; i < sizeof(bad_flags); ++i) {
        CHECK(input(&f, HIGH, physical, 16, bad_flags[i], 10, &consumed) !=
              XLINK_OK);
    }
    physical[15] = 1;
    feed(&f, HIGH, physical, 16, 11, XLINK_CORRUPT, true);
    physical[15] = 0;
    physical[0] |= 4;
    feed(&f, HIGH, physical, 16, 11, XLINK_CORRUPT, true);
    physical[0] = 1;
    feed(&f, HIGH, physical, 16, 11, XLINK_CORRUPT, true);
    physical[0] = 3;
    CHECK(f.attempts == 0);
    feed(&f, HIGH, physical, 16, 11, XLINK_OK, true);
    CHECK(f.accepted == 1 && f.seen[0].size == 9 && f.seen[0].bytes[8] == 9);
}

static void watermark_and_implicit_generation(void) {
    fixture_t f;
    setup(&f, false, 2);
    uint8_t one[] = {3, 255, 1, 0, 0x77};
    feed(&f, LOW, one, sizeof(one), 10, XLINK_OK, true);
    one[1] = 0;
    feed(&f, LOW, one, sizeof(one), 11, XLINK_OK, true);
    feed(&f, LOW, one, sizeof(one), 12, XLINK_DUPLICATE, true);
    one[1] = 255;
    feed(&f, LOW, one, sizeof(one), 13, XLINK_DENIED, true);
    one[1] = 128;
    feed(&f, LOW, one, sizeof(one), 15, XLINK_DENIED, true);
    one[1] = 5;
    feed(&f, LOW, one, sizeof(one), 16, XLINK_OK, true);
    one[1] = 11;
    feed(&f, LOW, one, sizeof(one), 17, XLINK_EXHAUSTED, true);

    xlink_transport_barrier_t proof = isolated;
    proof.last_release_us = 30;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 31) !=
          XLINK_OK);
    proof.queues_drained = false;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 32) !=
          XLINK_OK);
    proof.queues_drained = true;
    proof.mapping_confirmed = false;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 32) !=
          XLINK_OK);
    proof.mapping_confirmed = true;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION, &proof, 32) !=
          XLINK_OK);
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 32) ==
          XLINK_OK);
    CHECK(xlink_transport_rx_close(&f.rx, LOW, GENERATION) != XLINK_OK);
    feed(&f, LOW, tail, sizeof(tail), 33, XLINK_NOT_FOUND, true);
    one[1] = 0;
    feed(&f, LOW, one, sizeof(one), 34, XLINK_OK, true);
    CHECK(f.accepted == 4 && f.seen[3].generation == GENERATION + 1);
    feed(&f, HIGH, complete, sizeof(complete), 36, XLINK_OK, true);
    CHECK(f.seen[4].generation == GENERATION && f.seen[4].can_id == HIGH);
}

static void rejection_frees_completed_record(void) {
    fixture_t f;
    setup(&f, false, 1);
    f.response = XLINK_DENIED;
    feed(&f, LOW, complete, sizeof(complete), 10, XLINK_DENIED, true);
    CHECK(f.attempts == 1 && f.accepted == 0);
    f.response = XLINK_OK;
    feed(&f, HIGH, complete, sizeof(complete), 11, XLINK_OK, true);
    CHECK(f.attempts == 2 && f.accepted == 1);
    uint8_t first[sizeof(head)];
    memcpy(first, head, sizeof(head));
    first[1]++;
    first[2] = 81;
    bool consumed;
    CHECK(input(&f, LOW, first, sizeof(first), f.flags, 12, &consumed) !=
          XLINK_OK);
    first[2] = 9;
    feed(&f, LOW, first, sizeof(first), 12, XLINK_OK, true);
    CHECK(xlink_transport_rx_close(&f.rx, LOW, GENERATION) == XLINK_OK);
    CHECK(xlink_transport_rx_close(&f.rx, HIGH, GENERATION) == XLINK_OK);
    CHECK(xlink_transport_rx_deinit(&f.rx) == XLINK_OK);
    CHECK(f.attempts == 2);
}

static void earliest_rx_deadline(void) {
    fixture_t f;
    setup(&f, false, 2);
    uint32_t lane = UINT32_MAX;
    uint64_t wake = UINT64_MAX;
    CHECK(!xlink_transport_rx_next(&f.rx, 8, &lane, &wake));
    CHECK(lane == UINT32_MAX && wake == UINT64_MAX);
    feed(&f, LOW, head, sizeof(head), 10, XLINK_OK, true);
    f.response = XLINK_BUSY;
    feed(&f, HIGH, complete, sizeof(complete), 10, XLINK_BUSY, true);
    CHECK(xlink_transport_rx_next(&f.rx, 12, &lane, &wake) && lane == LOW &&
          wake == 20);
    CHECK(xlink_transport_rx_next(&f.rx, 21, &lane, &wake) && lane == LOW &&
          wake == 21);
    CHECK(f.attempts == 1 && f.accepted == 0);
    CHECK(xlink_transport_rx_service(&f.rx, LOW, 21) == XLINK_TIMEOUT);
    CHECK(xlink_transport_rx_next(&f.rx, 21, &lane, &wake) && lane == HIGH &&
          wake == 21);
    CHECK(xlink_transport_rx_service(&f.rx, HIGH, 21) == XLINK_TIMEOUT);
    CHECK(!xlink_transport_rx_next(&f.rx, 21, &lane, &wake));
    f.response = XLINK_OK;
    CHECK(f.attempts == 1 && f.accepted == 0);
    uint8_t newer[sizeof(head)];
    memcpy(newer, head, sizeof(newer));
    ++newer[1];
    feed(&f, HIGH, newer, sizeof(newer), 22, XLINK_OK, true);
    feed(&f, LOW, newer, sizeof(newer), 23, XLINK_OK, true);
    CHECK(xlink_transport_rx_next(&f.rx, 24, &lane, &wake) && lane == HIGH &&
          wake == 32);
}

static void compact_replay_keeps_original_age(void) {
    fixture_t f;
    configure(&f, false, 2);
    f.lanes[0].mode = XLINK_TRANSPORT_COMPACT;
    f.lanes[0].max_record = 8;
    CHECK(xlink_transport_rx_init(&f.rx, &f.config) == XLINK_OK);
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION, &isolated, 2) ==
          XLINK_OK);
    uint8_t sample[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    feed(&f, LOW, sample, sizeof(sample), 10, XLINK_OK, true);
    feed(&f, LOW, sample, sizeof(sample), 60, XLINK_DUPLICATE, true);
    feed(&f, LOW, sample, sizeof(sample), 110, XLINK_DUPLICATE, true);
    feed(&f, LOW, sample, sizeof(sample), 111, XLINK_EXHAUSTED, true);
    CHECK(f.accepted == 1 && f.attempts == 1);
    xlink_transport_barrier_t proof = isolated;
    proof.last_release_us = 110;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 112) ==
          XLINK_OK);
    f.response = XLINK_BUSY;
    feed(&f, LOW, sample, sizeof(sample), 120, XLINK_BUSY, true);
    feed(&f, LOW, sample, sizeof(sample), 125, XLINK_DUPLICATE, true);
    feed(&f, LOW, sample, sizeof(sample), 130, XLINK_TIMEOUT, true);
    f.response = XLINK_OK;
    feed(&f, LOW, sample, sizeof(sample), 131, XLINK_TIMEOUT, true);
    CHECK(f.accepted == 1 && f.attempts == 2);
    ++sample[0];
    feed(&f, LOW, sample, sizeof(sample), 132, XLINK_OK, true);
    CHECK(f.accepted == 2 && f.seen[2].generation == GENERATION + 1);
}

static void late_arrival_invalidates_only_its_mapping(void) {
    fixture_t f;
    setup(&f, false, 2);
    feed(&f, LOW, head, sizeof(head), 10, XLINK_OK, true);
    CHECK(xlink_transport_rx_close(&f.rx, LOW, GENERATION) == XLINK_OK);
    feed(&f, LOW, middle, sizeof(middle), 19, XLINK_DENIED, true);
    feed(&f, HIGH, complete, sizeof(complete), 29, XLINK_OK, true);
    xlink_transport_barrier_t proof = isolated;
    proof.last_release_us = 10;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 30) ==
          XLINK_DENIED);
    proof.last_release_us = 17;
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION + 1, &proof, 30) ==
          XLINK_OK);
    feed(&f, LOW, tail, sizeof(tail), 31, XLINK_NOT_FOUND, true);
    CHECK(f.accepted == 1 && f.seen[0].can_id == HIGH);
}

static void manifest_proof_and_clock_bounds(void) {
    fixture_t f;
    configure(&f, false, 2);
    f.lanes[0].window = 128;
    CHECK(xlink_transport_rx_init(&f.rx, &f.config) == XLINK_INVALID);
    f.lanes[0].window = 2;
    f.lanes[0].rate_hz = UINT32_MAX;
    f.lanes[0].residence_us = UINT32_MAX;
    CHECK(xlink_transport_rx_init(&f.rx, &f.config) == XLINK_INVALID);
    f.lanes[0].rate_hz = 1000;
    f.lanes[0].residence_us = 2;
    CHECK(xlink_transport_rx_init(&f.rx, &f.config) == XLINK_OK);
    CHECK(xlink_transport_rx_bind(&f.rx, LOW, GENERATION, &isolated, 2) ==
          XLINK_OK);
    CHECK(xlink_transport_rx_bind(&f.rx, HIGH, GENERATION, &isolated, 2) ==
          XLINK_OK);
    f.response = XLINK_BUSY;
    feed(&f, LOW, complete, sizeof(complete), UINT64_MAX - 10, XLINK_BUSY,
         true);
    feed(&f, HIGH, head, sizeof(head), UINT64_MAX - 1, XLINK_EXHAUSTED, true);
    CHECK(f.attempts == 1 && f.seen[0].deadline == UINT64_MAX);
    CHECK(xlink_transport_rx_service(&f.rx, LOW, UINT64_MAX) == XLINK_TIMEOUT &&
          f.attempts == 1);
}

int main(void) {
    original_deadline_with_upper_backpressure();
    independent_lanes_and_lost_prefix();
    exhausted_context_does_not_consume_input();
    manifest_proof_and_clock_bounds();
    late_arrival_invalidates_only_its_mapping();
    earliest_rx_deadline();
    compact_replay_keeps_original_age();
    fd_geometry_and_invalid_formats();
    watermark_and_implicit_generation();
    rejection_frees_completed_record();
    return 0;
}
