/**
 * \file            test_transport.c
 * \brief           Verify TX arbitration, driver ownership and final access
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/transport_leaf.h>
#include <xlink/transport_rx.h>
#include <xlink/transport_tx.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);         \
            abort();                                                           \
        }                                                                      \
    } while (0)

enum {
    BACKGROUND,
    CONTROL,
    LANES,
    GEN = 7,
    BULK_ID = 0x10000001,
    CONTROL_ID = 0x08000002
};

static const uint8_t nine[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};

typedef struct {
    size_t calls;
    xlink_status_t status;
} completion_t;

typedef struct {
    xlink_transport_tx_t tx;
    xlink_transport_tx_lane_t lanes[LANES];
    xlink_transport_tx_slot_t slots[LANES];
    xlink_transport_tx_config_t config;
    uint8_t stores[LANES][80], frame[64];
    xlink_transport_offer_t result[LANES];
    unsigned attempts[LANES];
    xlink_transport_ticket_t ticket;
    const xlink_transport_frame_t* held;
    uint8_t last[64], last_length, last_flags;
    uint32_t last_id;
    uint64_t now;
    uint64_t after_snapshot;
    uint64_t after_offer;
} fixture_t;

static uint64_t clock_us(void* context) {
    fixture_t* f = context;
    uint64_t snapshot = f->now;
    if (f->after_snapshot) {
        f->now = f->after_snapshot;
        f->after_snapshot = 0;
    }
    return snapshot;
}

static void released(void* context, xlink_status_t status) {
    completion_t* event = context;
    ++event->calls;
    event->status = status;
}

static xlink_transport_offer_t offer(void* context,
                                     const xlink_transport_frame_t* frame,
                                     xlink_transport_ticket_t ticket) {
    fixture_t* f = context;
    CHECK(frame->can_id == BULK_ID || frame->can_id == CONTROL_ID);
    unsigned lane = frame->can_id == BULK_ID ? BACKGROUND : CONTROL;
    ++f->attempts[lane];
    CHECK(frame->data && frame->size <= sizeof(f->last));
    memcpy(f->last, frame->data, frame->size);
    f->last_length = frame->size;
    f->last_flags = frame->flags;
    f->last_id = frame->can_id;
    f->ticket = ticket;
    if (f->after_offer) {
        f->now = f->after_offer;
        f->after_offer = 0;
    }
    if (f->result[lane] == XLINK_TRANSPORT_BORROWED) {
        f->held = frame;
    }
    return f->result[lane];
}

static void configure(fixture_t* f, uint8_t active) {
    *f = (fixture_t){0};
    f->config =
        (xlink_transport_tx_config_t){.lanes = f->lanes,
                                      .slots = f->slots,
                                      .count = LANES,
                                      .max_active = active,
                                      .frame_data = f->frame,
                                      .frame_capacity = sizeof(f->frame),
                                      .now = clock_us,
                                      .clock_context = f,
                                      .offer = offer,
                                      .driver_context = f};
    for (unsigned i = 0; i < LANES; ++i) {
        f->lanes[i] = (xlink_transport_tx_lane_t){
            .can_id = i == BACKGROUND ? BULK_ID : CONTROL_ID,
            .generation = GEN,
            .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC,
            .max_record = sizeof(f->stores[i]),
            .first_transfer_id = 42,
            .period_us = 1,
            .burst = 4,
            .residence_us = 2,
            .max_lifetime_us = 10000};
        f->slots[i] = (xlink_transport_tx_slot_t){
            .copy_data = f->stores[i], .copy_capacity = sizeof(f->stores[i])};
    }
}

static xlink_status_t submit(fixture_t* f, uint8_t lane, uint64_t generation,
                             const uint8_t* bytes, uint16_t size,
                             uint64_t deadline, uint8_t ownership,
                             completion_t* completion) {
    const xlink_transport_tx_record_t record = {.data = bytes,
                                                .size = size,
                                                .deadline_us = deadline,
                                                .ownership = ownership,
                                                .release = completion ? released
                                                                      : NULL,
                                                .context = completion};
    return xlink_transport_tx_submit(&f->tx, lane, generation, &record);
}

static size_t step(fixture_t* f, size_t budget) {
    size_t count = SIZE_MAX;
    CHECK(xlink_transport_tx_step(&f->tx, budget, &count) == XLINK_OK &&
          count <= budget);
    return count;
}

static void run_ready(fixture_t* f) {
    uint64_t wake;
    unsigned bound = 128;
    while (xlink_transport_tx_next(&f->tx, f->now, &wake) && wake <= f->now) {
        CHECK(bound-- > 0);
        CHECK(step(f, 1) == 1);
    }
}

static void copy_busy_and_writable(void) {
    fixture_t f;
    configure(&f, 2);
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    uint8_t bytes[sizeof(nine)];
    memcpy(bytes, nine, sizeof(bytes));
    completion_t a = {0}, b = {0};
    f.result[BACKGROUND] = XLINK_TRANSPORT_BUSY;
    CHECK(submit(&f, BACKGROUND, GEN, bytes, sizeof(bytes), 40,
                 XLINK_TRANSPORT_COPY, &a) == XLINK_OK);
    memset(bytes, 0, sizeof(bytes));
    CHECK(step(&f, 0) == 0 && f.attempts[BACKGROUND] == 0);
    CHECK(step(&f, 1) == 1 && f.attempts[BACKGROUND] == 1);
    const uint8_t first[] = {1, 42, 9, 0, 1, 2, 3, 4};
    CHECK(f.last_id == BULK_ID && f.last_length == sizeof(first));
    CHECK(memcmp(f.last, first, sizeof(first)) == 0);
    uint64_t wake;
    CHECK(xlink_transport_tx_next(&f.tx, f.now, &wake) && wake == 40);
    CHECK(step(&f, 16) == 0 && f.attempts[BACKGROUND] == 1);
    CHECK(submit(&f, CONTROL, GEN, nine, 1, 30, XLINK_TRANSPORT_COPY, &b) ==
          XLINK_OK);
    run_ready(&f);
    CHECK(b.calls == 1 && b.status == XLINK_OK && a.calls == 0);
    CHECK(f.attempts[CONTROL] == 1 && f.attempts[BACKGROUND] == 1);
    CHECK(xlink_transport_tx_writable(&f.tx, BACKGROUND, GEN - 1) != XLINK_OK);
    CHECK(step(&f, 1) == 0);
    f.result[BACKGROUND] = XLINK_TRANSPORT_COPIED;
    CHECK(xlink_transport_tx_writable(&f.tx, BACKGROUND, GEN) == XLINK_OK);
    CHECK(step(&f, 1) == 1 && f.last_length == sizeof(first));
    CHECK(memcmp(f.last, first, sizeof(first)) == 0);
    run_ready(&f);
    const uint8_t last[] = {2, 42, 8, 0, 9};
    CHECK(f.attempts[BACKGROUND] == 4 && f.last_length == sizeof(last));
    CHECK(memcmp(f.last, last, sizeof(last)) == 0 && a.calls == 1 &&
          a.status == XLINK_OK);
    CHECK(!xlink_transport_tx_next(&f.tx, f.now, &wake));
}

static void last_driver_access_after_stop(void) {
    fixture_t f, other;
    configure(&f, 2);
    configure(&other, 2);
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    CHECK(xlink_transport_tx_init(&other.tx, &other.config) == XLINK_OK);
    f.result[BACKGROUND] = XLINK_TRANSPORT_BORROWED;
    completion_t old = {0}, fresh = {0}, sibling = {0};
    CHECK(submit(&f, BACKGROUND, GEN, nine, sizeof(nine), 20,
                 XLINK_TRANSPORT_BORROW, &old) == XLINK_OK);
    CHECK(step(&f, 1) == 1 && f.held);
    xlink_transport_ticket_t old_ticket = f.ticket;
    const uint8_t first[] = {1, 42, 9, 0, 1, 2, 3, 4};
    CHECK(f.held->size == sizeof(first) &&
          memcmp(f.held->data, first, sizeof(first)) == 0);
    CHECK(xlink_transport_tx_cancel(&f.tx, BACKGROUND, GEN) == XLINK_OK);
    CHECK(xlink_transport_tx_stop(&f.tx, BACKGROUND, GEN) == XLINK_OK);
    CHECK(!xlink_transport_tx_drained(&f.tx, BACKGROUND));
    CHECK(xlink_transport_tx_deinit(&f.tx) == XLINK_BUSY);
    f.now = 21;
    run_ready(&f);
    CHECK(old.calls == 0 && f.attempts[BACKGROUND] == 1);
    CHECK(submit(&other, CONTROL, GEN, nine, 1, 20, XLINK_TRANSPORT_COPY,
                 &sibling) == XLINK_OK);
    run_ready(&other);
    CHECK(sibling.calls == 1 && sibling.status == XLINK_OK);
    CHECK(f.held->size == sizeof(first) &&
          memcmp(f.held->data, first, sizeof(first)) == 0);
    xlink_transport_ticket_t wrong = old_ticket;
    ++wrong.generation;
    CHECK(xlink_transport_tx_complete(&f.tx, wrong) == XLINK_NOT_FOUND);
    wrong = old_ticket;
    wrong.serial += UINT64_C(1) << 32;
    CHECK(xlink_transport_tx_complete(&f.tx, wrong) == XLINK_NOT_FOUND);
    CHECK(!xlink_transport_tx_drained(&f.tx, BACKGROUND) && old.calls == 0);
    CHECK(xlink_transport_tx_complete(&f.tx, old_ticket) == XLINK_OK);
    CHECK(xlink_transport_tx_complete(&f.tx, old_ticket) == XLINK_NOT_FOUND);
    run_ready(&f);
    CHECK(old.calls == 1 && old.status == XLINK_CANCELLED);
    CHECK(xlink_transport_tx_drained(&f.tx, BACKGROUND));
    xlink_transport_barrier_t proof = {.both_closed = true,
                                       .queues_drained = true,
                                       .mapping_confirmed = true,
                                       .last_release_us = f.now};
    ++f.now;
    CHECK(xlink_transport_tx_rebind(&f.tx, BACKGROUND, GEN + 1, &proof) !=
          XLINK_OK);
    ++f.now;
    CHECK(xlink_transport_tx_rebind(&f.tx, BACKGROUND, GEN + 1, &proof) ==
          XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 50, XLINK_TRANSPORT_BORROW,
                 &fresh) != XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN + 1, nine, 1, 50, XLINK_TRANSPORT_BORROW,
                 &fresh) == XLINK_OK);
    CHECK(step(&f, 1) == 1);
    xlink_transport_ticket_t new_ticket = f.ticket;
    CHECK(new_ticket.serial != old_ticket.serial &&
          new_ticket.generation == GEN + 1);
    CHECK(xlink_transport_tx_complete(&f.tx, old_ticket) == XLINK_NOT_FOUND);
    CHECK(fresh.calls == 0);
    CHECK(xlink_transport_tx_complete(&f.tx, new_ticket) == XLINK_OK);
    run_ready(&f);
    CHECK(fresh.calls == 1 && fresh.status == XLINK_OK && old.calls == 1);
}

static void tickets_are_bound_to_the_issuing_interface(void) {
    fixture_t bus[2];
    completion_t release[2] = {0};
    const uint8_t payload[] = {0xa1, 0xb2};
    for (size_t i = 0; i < 2; ++i) {
        configure(&bus[i], 1);
        CHECK(xlink_transport_tx_init(&bus[i].tx, &bus[i].config) == XLINK_OK);
        bus[i].result[BACKGROUND] = XLINK_TRANSPORT_BORROWED;
        CHECK(submit(&bus[i], BACKGROUND, GEN, &payload[i], 1, 50,
                     XLINK_TRANSPORT_BORROW, &release[i]) == XLINK_OK);
        CHECK(step(&bus[i], 1) == 1 && bus[i].held);
    }
    const xlink_transport_ticket_t a = bus[0].ticket, b = bus[1].ticket;
    CHECK(a.generation == b.generation && a.serial == b.serial &&
          a.issuer != b.issuer);
    CHECK(xlink_transport_tx_complete(&bus[0].tx, b) == XLINK_NOT_FOUND);
    CHECK(xlink_transport_tx_complete(&bus[1].tx, a) == XLINK_NOT_FOUND);
    for (size_t i = 0; i < 2; ++i) {
        CHECK(step(&bus[i], 1) == 0 && release[i].calls == 0);
        CHECK(bus[i].held->size == 5 && bus[i].held->data[4] == payload[i]);
        CHECK(submit(&bus[i], BACKGROUND, GEN, &payload[i], 1, 50,
                     XLINK_TRANSPORT_BORROW, &release[i]) == XLINK_BUSY);
    }
    CHECK(xlink_transport_tx_complete(&bus[1].tx, b) == XLINK_OK);
    run_ready(&bus[1]);
    CHECK(release[1].calls == 1 && release[1].status == XLINK_OK);
    CHECK(release[0].calls == 0 && bus[0].held->data[4] == payload[0]);
    CHECK(xlink_transport_tx_complete(&bus[1].tx, b) == XLINK_NOT_FOUND);
    CHECK(xlink_transport_tx_complete(&bus[0].tx, a) == XLINK_OK);
    run_ready(&bus[0]);
    CHECK(release[0].calls == 1 && release[0].status == XLINK_OK);
    CHECK(xlink_transport_tx_complete(&bus[0].tx, a) == XLINK_NOT_FOUND);
}

static void refusal_expiry_and_driver_failure(void) {
    fixture_t f;
    configure(&f, 1);
    f.lanes[BACKGROUND].max_record = 9;
    f.lanes[BACKGROUND].burst = 1;
    f.lanes[BACKGROUND].period_us = 10;
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    completion_t event = {0};
    uint8_t bytes[10] = {0};
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 0, 5, XLINK_TRANSPORT_COPY,
                 &event) != XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 10, 5, XLINK_TRANSPORT_COPY,
                 &event) != XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 1, 0, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_TIMEOUT);
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 1, 5, XLINK_TRANSPORT_BORROW,
                 NULL) != XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 9, 5, XLINK_TRANSPORT_BORROW,
                 &event) == XLINK_OK);
    CHECK(event.calls == 0);
    f.now = 5;
    run_ready(&f);
    CHECK(event.calls == 1 && event.status == XLINK_TIMEOUT &&
          f.attempts[BACKGROUND] == 0);
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 3, 50, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_BUSY);
    f.now = 10;
    f.result[BACKGROUND] = XLINK_TRANSPORT_FAILED;
    CHECK(submit(&f, BACKGROUND, GEN, bytes, 3, 50, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_OK);
    run_ready(&f);
    CHECK(event.calls == 2 && event.status == XLINK_IO &&
          f.attempts[BACKGROUND] == 1);
    CHECK(f.last[1] == 43);
}

static void timeout_holds_the_final_borrow(void) {
    fixture_t f;
    configure(&f, 2);
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    completion_t event = {0};
    f.result[BACKGROUND] = XLINK_TRANSPORT_BORROWED;
    CHECK(submit(&f, BACKGROUND, GEN, nine, 9, 5, XLINK_TRANSPORT_BORROW,
                 &event) == XLINK_OK);
    CHECK(step(&f, 1) == 1 && f.held && f.held->data[4] == 1);
    xlink_transport_ticket_t ticket = f.ticket;
    f.now = 5;
    run_ready(&f);
    CHECK(event.calls == 0 && f.attempts[BACKGROUND] == 1);
    uint64_t wake;
    CHECK(!xlink_transport_tx_next(&f.tx, f.now, &wake));
    CHECK(step(&f, 16) == 0 && f.held->data[7] == 4);
    CHECK(xlink_transport_tx_complete(&f.tx, ticket) == XLINK_OK);
    run_ready(&f);
    CHECK(event.calls == 1 && event.status == XLINK_TIMEOUT &&
          f.attempts[BACKGROUND] == 1);
}

typedef struct {
    const uint8_t* raw[LANES];
    uint16_t sizes[LANES];
    uint64_t now, control_done;
    unsigned order[LANES], adopted;
} bus_t;

static xlink_status_t adopt(void* context,
                            const xlink_transport_rx_record_t* record) {
    bus_t* bus = context;
    unsigned i = record->lane->can_id == BULK_ID ? BACKGROUND : CONTROL;
    CHECK(bus->adopted < LANES && record->size == bus->sizes[i]);
    CHECK(memcmp(record->data, bus->raw[i], bus->sizes[i]) == 0);
    bus->order[bus->adopted++] = i;
    if (i == CONTROL) {
        bus->control_done = bus->now;
    }
    return XLINK_OK;
}

/* M1's bus model charges 160 us for each copied Classic data frame. Release
 * callbacks have no wire occupancy. Control becomes available after frame 1. */
static void interleaving(uint8_t credits, uint64_t expected_latency) {
    fixture_t f;
    configure(&f, credits);
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    uint8_t background[74], control[51], buffers[LANES][80];
    memset(background, 0xa1, sizeof(background));
    memset(control, 0xb2, sizeof(control));
    bus_t bus = {.raw = {background, control},
                 .sizes = {sizeof(background), sizeof(control)}};
    xlink_transport_rx_t rx = {0};
    xlink_transport_rx_lane_t lanes[LANES];
    xlink_transport_rx_slot_t slots[LANES];
    const xlink_transport_barrier_t cold = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    for (size_t i = 0; i < LANES; ++i) {
        lanes[i] =
            (xlink_transport_rx_lane_t){.can_id = f.lanes[i].can_id,
                                        .peer = 17,
                                        .channel = (uint16_t)i,
                                        .max_record = sizeof(buffers[i]),
                                        .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC,
                                        .lifetime_us = 10000,
                                        .silence_us = 100000,
                                        .rate_hz = 1000,
                                        .burst = 1,
                                        .window = 127};
        slots[i] = (xlink_transport_rx_slot_t){.data = buffers[i],
                                               .capacity = sizeof(buffers[i])};
    }
    const xlink_transport_rx_config_t config = {.lanes = lanes,
                                                .slots = slots,
                                                .accept = adopt,
                                                .context = &bus,
                                                .interface_id = 1,
                                                .lane_count = LANES,
                                                .max_active = credits};
    CHECK(xlink_transport_rx_init(&rx, &config) == XLINK_OK);
    for (size_t i = 0; i < LANES; ++i) {
        CHECK(xlink_transport_rx_bind(&rx, lanes[i].can_id, GEN, &cold, 0) ==
              XLINK_OK);
    }
    completion_t a = {0}, b = {0};
    CHECK(submit(&f, BACKGROUND, GEN, background, sizeof(background), 10000,
                 XLINK_TRANSPORT_COPY, &a) == XLINK_OK);
    bool control_ready = false;
    unsigned frames = 0;
    for (unsigned operation = 0; operation < 40 && (a.calls + b.calls < 2);
         ++operation) {
        if (!control_ready && bus.now >= 160) {
            xlink_status_t status =
                submit(&f, CONTROL, GEN, control, sizeof(control), 10000,
                       XLINK_TRANSPORT_COPY, &b);
            CHECK(status == XLINK_OK || status == XLINK_BUSY);
            control_ready = status == XLINK_OK;
        }
        unsigned before = f.attempts[BACKGROUND] + f.attempts[CONTROL];
        CHECK(step(&f, 1) == 1);
        if (f.attempts[BACKGROUND] + f.attempts[CONTROL] == before) {
            continue;
        }
        ++frames;
        bool control_frame =
            credits == 1 ? frames > 19 : frames > 1 && frames <= 14;
        CHECK(f.last_id == (control_frame ? CONTROL_ID : BULK_ID));
        bus.now += 160;
        f.now = bus.now;
        bool consumed = false;
        const xlink_transport_frame_t physical = {.can_id = f.last_id,
                                                  .data = f.last,
                                                  .size = f.last_length,
                                                  .flags = f.last_flags};
        CHECK(xlink_transport_rx_feed(&rx, &physical, bus.now, &consumed) ==
                  XLINK_OK &&
              consumed);
    }
    CHECK(control_ready && a.calls == 1 && b.calls == 1 &&
          a.status == XLINK_OK && b.status == XLINK_OK);
    CHECK(frames == 32 && bus.adopted == 2 &&
          bus.order[0] == (credits == 1 ? BACKGROUND : CONTROL));
    CHECK(bus.control_done - 160 == expected_latency && bus.now == 5120);
}

static void mixed_keys_and_incomplete_reservations(void) {
    fixture_t f;
    configure(&f, 2);
    f.lanes[CONTROL].mode = XLINK_TRANSPORT_COMPACT;
    f.lanes[CONTROL].max_record = 8;
    f.lanes[CONTROL].can_id = BULK_ID ^ (UINT32_C(1) << 26);
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_DUPLICATE);
    f.lanes[CONTROL].can_id = CONTROL_ID;
    f.config.frame_capacity = 7;
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_NO_SPACE);
    f.config.frame_capacity = 8;
    f.slots[CONTROL].copy_data = f.stores[BACKGROUND] + 1;
    f.slots[CONTROL].copy_capacity = 8;
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_INVALID);
    f.slots[CONTROL].copy_data = f.stores[CONTROL];
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    const uint8_t compact[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    CHECK(submit(&f, CONTROL, GEN, compact, 7, 10, XLINK_TRANSPORT_COPY,
                 NULL) == XLINK_INVALID);
    CHECK(submit(&f, CONTROL, GEN, compact, 8, 10, XLINK_TRANSPORT_COPY,
                 NULL) == XLINK_OK);
    run_ready(&f);
    CHECK(f.attempts[CONTROL] == 1 && f.last_id == CONTROL_ID &&
          f.last_length == 8);
    CHECK(f.last_flags == XLINK_TRANSPORT_EXTENDED &&
          memcmp(f.last, compact, 8) == 0);
}

static void strict_deadline_at_driver_handoff(void) {
    fixture_t f;
    configure(&f, 2);
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    completion_t event = {0};
    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 5, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_OK);
    f.now = 4;
    f.after_snapshot = 5;
    run_ready(&f);
    CHECK(event.calls == 1 && event.status == XLINK_TIMEOUT &&
          f.attempts[BACKGROUND] == 0);

    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 10, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_OK);
    f.now = 9;
    f.after_offer = 10;
    run_ready(&f);
    CHECK(event.calls == 2 && event.status == XLINK_TIMEOUT &&
          f.attempts[BACKGROUND] == 1);
}

static void transfer_id_wrap_respects_last_read(void) {
    fixture_t f;
    configure(&f, 1);
    f.lanes[BACKGROUND].first_transfer_id = UINT8_MAX;
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    completion_t event = {0};
    f.result[BACKGROUND] = XLINK_TRANSPORT_BORROWED;
    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 50, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_OK);
    CHECK(step(&f, 1) == 1 && f.last[1] == UINT8_MAX);
    f.now = 20;
    const xlink_transport_ticket_t prior = f.ticket;
    CHECK(xlink_transport_tx_complete(&f.tx, prior) == XLINK_OK);
    run_ready(&f);
    CHECK(event.calls == 1 && event.status == XLINK_OK);
    f.now = 21;
    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 50, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_BUSY);
    f.now = 22;
    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 50, XLINK_TRANSPORT_COPY,
                 &event) == XLINK_OK);
    CHECK(step(&f, 1) == 1 && f.ticket.serial != prior.serial &&
          f.ticket.generation == prior.generation);
    CHECK(xlink_transport_tx_complete(&f.tx, prior) == XLINK_NOT_FOUND);
    CHECK(event.calls == 1);
    CHECK(xlink_transport_tx_complete(&f.tx, f.ticket) == XLINK_OK);
    run_ready(&f);
    CHECK(f.last[1] == 0 && event.calls == 2 && event.status == XLINK_OK);
}

static void rebind_preserves_rate_contract(void) {
    fixture_t f;
    configure(&f, 2);
    f.lanes[BACKGROUND].burst = 1;
    f.lanes[BACKGROUND].period_us = 12;
    CHECK(xlink_transport_tx_init(&f.tx, &f.config) == XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN, nine, 1, 25, XLINK_TRANSPORT_COPY,
                 NULL) == XLINK_OK);
    run_ready(&f);
    CHECK(xlink_transport_tx_stop(&f.tx, BACKGROUND, GEN) == XLINK_OK);
    const xlink_transport_barrier_t proof = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    f.now = 4;
    CHECK(xlink_transport_tx_rebind(&f.tx, BACKGROUND, GEN + 1, &proof) ==
          XLINK_OK);
    CHECK(submit(&f, BACKGROUND, GEN + 1, nine, 1, 25, XLINK_TRANSPORT_COPY,
                 NULL) == XLINK_BUSY);
    f.now = 12;
    CHECK(submit(&f, BACKGROUND, GEN + 1, nine, 1, 25, XLINK_TRANSPORT_COPY,
                 NULL) == XLINK_OK);
    run_ready(&f);
    CHECK(f.attempts[BACKGROUND] == 2);
}

typedef struct {
    uint8_t last[8];
    unsigned calls;
    xlink_status_t response;
} copied_driver_t;

static xlink_status_t copy_compact(void* context,
                                   const xlink_transport_frame_t* wire) {
    copied_driver_t* driver = context;
    CHECK(wire->can_id == UINT32_C(0x08000123) &&
          wire->flags == XLINK_TRANSPORT_EXTENDED);
    CHECK(wire->size == sizeof(driver->last));
    memcpy(driver->last, wire->data, wire->size);
    ++driver->calls;
    return driver->response;
}

static void compact_publisher_contract(void) {
    copied_driver_t driver = {0};
    xlink_transport_compact_publisher_t port = {
        .can_id = UINT32_C(0x08000123),
        .source_generation = 7,
        .target_generation = 9,
        .requirements = XLINK_TRANSPORT_TRUSTED_LINK,
        .copy = copy_compact,
        .context = &driver};
    uint8_t velocity[] = {0x85, 0xff, 0x2d, 0};
    xlink_kernel_message_t sample = {.source_generation = 7,
                                     .target_generation = 9,
                                     .sequence = UINT32_C(0x01020304),
                                     .data = velocity,
                                     .size = sizeof(velocity)};
    port.requirements = 0;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_DENIED);
    const uint8_t extra_features[] = {XLINK_TRANSPORT_REQUIRE_AUTH,
                                      XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK};
    for (size_t i = 0; i < sizeof(extra_features); ++i) {
        port.requirements = XLINK_TRANSPORT_TRUSTED_LINK | extra_features[i];
        CHECK(xlink_transport_compact_publish(&port, &sample) ==
              XLINK_UNSUPPORTED);
    }
    port.requirements = XLINK_TRANSPORT_TRUSTED_LINK;
    port.can_id |= UINT32_C(1) << 29;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_INVALID);
    port.can_id = UINT32_C(0x08000123);
    --sample.source_generation;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_DENIED);
    ++sample.source_generation;
    --sample.target_generation;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_DENIED);
    ++sample.target_generation;
    const xlink_kernel_rpc_t rpc = {.requester_generation = 7};
    sample.rpc = &rpc;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_UNSUPPORTED);
    sample.rpc = NULL;
    const uint64_t deadline = 50;
    sample.expires_us = &deadline;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_UNSUPPORTED);
    sample.expires_us = NULL;
    sample.size = 3;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_INVALID);
    sample.size = sizeof(velocity);
    CHECK(driver.calls == 0);

    const xlink_status_t results[] = {XLINK_BUSY, XLINK_IO, XLINK_OK};
    const uint8_t expected[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); ++i) {
        driver.response = results[i];
        CHECK(xlink_transport_compact_publish(&port, &sample) == results[i]);
        CHECK(driver.calls == i + 1U &&
              !memcmp(driver.last, expected, sizeof(expected)));
    }
    memset(velocity, 0, sizeof(velocity));
    CHECK(!memcmp(driver.last, expected, sizeof(expected)));
}

int main(void) {
    compact_publisher_contract();
    mixed_keys_and_incomplete_reservations();
    copy_busy_and_writable();
    refusal_expiry_and_driver_failure();
    last_driver_access_after_stop();
    tickets_are_bound_to_the_issuing_interface();
    timeout_holds_the_final_borrow();
    strict_deadline_at_driver_handoff();
    transfer_id_wrap_respects_last_read();
    rebind_preserves_rate_contract();
    interleaving(1, 4960);
    interleaving(2, 2080);
    return 0;
}
