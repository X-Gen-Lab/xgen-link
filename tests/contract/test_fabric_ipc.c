/**
 * \file            test_fabric_ipc.c
 * \brief           Verify bounded IPC and shared buffer ownership
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/fabric/pool.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%d: %s\n", __LINE__, #condition);                 \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    uint64_t notification;
    unsigned delivered;
    unsigned fences;
    unsigned proofs;
    uint8_t value;
    bool guarded;
    bool refuse_guard;
    bool defer_settlement;
    bool callback_busy;
    bool fenced;
} fixture_t;

static const xlink_fabric_domain_identity_t source = {
    .boot_incarnation = 7, .generation = 15, .device_id = 1, .domain_id = 3};
static const xlink_fabric_domain_identity_t target = {
    .boot_incarnation = 7, .generation = 17, .device_id = 1, .domain_id = 4};

static bool try_enter(void* context) {
    fixture_t* f = context;
    if (f->guarded || f->refuse_guard) {
        f->refuse_guard = false;
        return false;
    }
    f->guarded = true;
    return true;
}

static void leave(void* context) {
    ((fixture_t*)context)->guarded = false;
}

static void wake(void* context, uint64_t generation) {
    fixture_t* f = context;
    f->notification = f->guarded ? 0 : generation;
}

static xlink_status_t accept(void* context, const xlink_record_t* record) {
    fixture_t* f = context;
    if (f->guarded || record->first_us != 5 || record->deadline_us != 12 ||
        record->size != 1 || record->data[0] != f->value) {
        return XLINK_CORRUPT;
    }
    f->refuse_guard = f->defer_settlement;
    if (f->callback_busy) {
        return XLINK_BUSY;
    }
    ++f->delivered;
    return XLINK_OK;
}

static xlink_status_t fence(void* context, uint64_t generation) {
    fixture_t* f = context;
    ++f->fences;
    if (f->guarded || generation != 31) {
        return XLINK_CORRUPT;
    }
    return f->fenced ? XLINK_OK : XLINK_BUSY;
}

static xlink_fabric_ipc_config_t
channel_config(fixture_t* f, xlink_fabric_ipc_slot_t* slots, uint8_t* payload,
               uint16_t capacity, xlink_fabric_ipc_mode_t mode) {
    return (xlink_fabric_ipc_config_t){.source = source,
                                       .target = target,
                                       .sync = {try_enter, leave, f},
                                       .slots = slots,
                                       .payload = payload,
                                       .payload_bytes = capacity,
                                       .generation = 31,
                                       .notify = wake,
                                       .notify_context = f,
                                       .capacity = capacity,
                                       .max_record = 1,
                                       .mode = mode};
}

static int fifo_contract(void) {
    fixture_t f = {.value = 41, .callback_busy = true};
    xlink_fabric_ipc_t channel = {0};
    xlink_fabric_ipc_slot_t slots[2];
    uint8_t payload[2], byte = 41;
    xlink_fabric_ipc_config_t config =
        channel_config(&f, slots, payload, 2, XLINK_FABRIC_FIFO);
    xlink_fabric_ipc_sender_t sender = {&channel, 31, source, target};
    xlink_fabric_ipc_receiver_t receiver = {.channel = &channel,
                                            .generation = 31,
                                            .source = source,
                                            .target = target};
    const xlink_record_t record = {&byte, 1, 5, 12};
    uint16_t count = 42;
    xlink_fabric_ipc_config_t alias = config;
    alias.payload = (uint8_t*)slots;
    CHECK(xlink_fabric_ipc_init(&channel, &alias) == XLINK_INVALID);
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_OK);
    CHECK(xlink_fabric_ipc_pending(&channel, 30, &count) == XLINK_DENIED &&
          count == 42);
    ++sender.target.boot_incarnation;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 7) == XLINK_DENIED);
    sender.target = target;
    f.refuse_guard = true;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 7) == XLINK_BUSY);
    CHECK(xlink_fabric_ipc_pending(&channel, 31, &count) == XLINK_OK &&
          count == 0 && f.notification == 0);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 7) == XLINK_OK &&
          f.notification == 31);
    ++byte;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 7) == XLINK_OK);
    ++byte;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 8) == XLINK_BUSY);

    CHECK(xlink_fabric_ipc_rx_step(&receiver, 4, accept, &f) == XLINK_BUSY);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 8, accept, &f) == XLINK_BUSY &&
          f.delivered == 0);
    f.callback_busy = false;
    f.defer_settlement = true;
    ++receiver.source.generation;
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 8, accept, &f) == XLINK_DENIED);
    receiver.source = source;
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 9, accept, &f) == XLINK_OK &&
          f.delivered == 1);
    CHECK(xlink_fabric_ipc_pending(&channel, 31, &count) == XLINK_OK &&
          count == 2);
    CHECK(xlink_fabric_ipc_quiesce(&channel, 31) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 9) == XLINK_DENIED);
    CHECK(xlink_fabric_ipc_retire(&channel, 31, false, fence, &f) ==
              XLINK_BUSY &&
          f.fences == 0);
    f.defer_settlement = false;
    f.value = 42;
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 10, accept, &f) == XLINK_OK &&
          f.delivered == 2);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 10, accept, &f) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_fabric_ipc_retire(&channel, 31, false, fence, &f) ==
          XLINK_BUSY);
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_BUSY);
    f.fenced = true;
    CHECK(xlink_fabric_ipc_retire(&channel, 31, false, fence, &f) == XLINK_OK);
    f.refuse_guard = true;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 10) == XLINK_DENIED &&
          f.refuse_guard);
    f.refuse_guard = false;
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_DENIED);
    ++config.generation;
    ++config.source.generation;
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 10) == XLINK_DENIED);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 10, accept, &f) == XLINK_DENIED);
    return 0;
}

static int latest_contract(void) {
    fixture_t f = {.value = 19};
    xlink_fabric_ipc_t channel = {0};
    xlink_fabric_ipc_slot_t slot;
    uint8_t payload, byte = 18;
    xlink_fabric_ipc_config_t config =
        channel_config(&f, &slot, &payload, 1, XLINK_FABRIC_LATEST);
    xlink_fabric_ipc_sender_t sender = {&channel, 31, source, target};
    xlink_fabric_ipc_receiver_t receiver = {.channel = &channel,
                                            .generation = 31,
                                            .source = source,
                                            .target = target};
    const xlink_record_t record = {&byte, 1, 5, 12};
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 8) == XLINK_OK);
    ++byte;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 9) == XLINK_OK);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 10, accept, &f) == XLINK_OK &&
          f.delivered == 1);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 11) == XLINK_OK);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 12, accept, &f) ==
              XLINK_TIMEOUT &&
          f.delivered == 1);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 12) == XLINK_TIMEOUT);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 11) == XLINK_TIMEOUT);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 11, accept, &f) == XLINK_INVALID);
    return 0;
}

static xlink_status_t last_access(void* context,
                                  const xlink_fabric_pool_lease_t* lease,
                                  xlink_fabric_pool_mode_t mode) {
    fixture_t* f = context;
    ++f->proofs;
    if (f->guarded || lease->generation != 31 ||
        (mode != XLINK_FABRIC_BORROW && mode != XLINK_FABRIC_TRANSFER)) {
        return XLINK_CORRUPT;
    }
    return f->fenced ? XLINK_OK : XLINK_BUSY;
}

static int pool_contract(void) {
    fixture_t f = {0};
    xlink_fabric_pool_t pool = {0};
    xlink_fabric_pool_slot_t slot;
    uint8_t block[2], *data = NULL;
    xlink_fabric_pool_config_t config = {.source = source,
                                         .target = target,
                                         .sync = {try_enter, leave, &f},
                                         .slots = &slot,
                                         .payload = block,
                                         .payload_bytes = sizeof(block),
                                         .generation = 31,
                                         .last_access = last_access,
                                         .context = &f,
                                         .capacity = 1,
                                         .block_size = sizeof(block)};
    xlink_fabric_pool_lease_t original, loan, returned;
    xlink_fabric_pool_view_t view;
    xlink_fabric_pool_config_t alias = config;
    alias.payload = (uint8_t*)&slot;
    CHECK(xlink_fabric_pool_init(&pool, &alias) == XLINK_INVALID);
    CHECK(xlink_fabric_pool_init(&pool, &config) == XLINK_OK);
    CHECK(xlink_fabric_pool_reserve(&pool, 31, &original, &data) == XLINK_OK);
    CHECK(data == block);
    data[0] = 33;
    CHECK(xlink_fabric_pool_offer(&pool, &original, XLINK_FABRIC_BORROW, 1,
                                  &loan) == XLINK_OK);
    CHECK(xlink_fabric_pool_cancel(&pool, &original) == XLINK_DENIED);
    CHECK(xlink_fabric_pool_take(&pool, &loan, &view) == XLINK_OK &&
          view.data[0] == 33 && view.size == 1 && !view.writable);
    CHECK(xlink_fabric_pool_take(&pool, &loan, &view) == XLINK_DENIED);
    CHECK(xlink_fabric_pool_reclaim(&pool, &loan, &returned) == XLINK_BUSY);
    CHECK(xlink_fabric_pool_reserve(&pool, 31, &returned, &data) == XLINK_BUSY);
    f.fenced = true;
    CHECK(xlink_fabric_pool_reclaim(&pool, &loan, &returned) == XLINK_OK &&
          returned.issue != original.issue && returned.issue != loan.issue);
    CHECK(xlink_fabric_pool_reclaim(&pool, &loan, &returned) == XLINK_DENIED &&
          f.proofs == 2);
    CHECK(xlink_fabric_pool_offer(&pool, &returned, XLINK_FABRIC_TRANSFER, 1,
                                  &loan) == XLINK_OK);
    CHECK(xlink_fabric_pool_take(&pool, &loan, &view) == XLINK_OK &&
          view.writable == block);
    view.writable[0] = 44;
    CHECK(xlink_fabric_pool_quiesce(&pool, 31) == XLINK_OK);
    CHECK(xlink_fabric_pool_reserve(&pool, 31, &returned, &data) ==
          XLINK_DENIED);
    CHECK(xlink_fabric_pool_retire(&pool, 31, fence, &f) == XLINK_BUSY &&
          f.fences == 0);
    CHECK(xlink_fabric_pool_reclaim(&pool, &loan, NULL) == XLINK_OK &&
          block[0] == 44);
    CHECK(xlink_fabric_pool_retire(&pool, 31, fence, &f) == XLINK_OK);
    f.refuse_guard = true;
    CHECK(xlink_fabric_pool_reclaim(&pool, &loan, NULL) == XLINK_DENIED &&
          f.refuse_guard);
    f.refuse_guard = false;
    ++config.generation;
    ++config.target.boot_incarnation;
    CHECK(xlink_fabric_pool_init(&pool, &config) == XLINK_OK);
    CHECK(xlink_fabric_pool_reclaim(&pool, &loan, NULL) == XLINK_DENIED);
    CHECK(xlink_fabric_pool_reserve(&pool, 32, &returned, &data) == XLINK_OK &&
          xlink_fabric_pool_cancel(&pool, &returned) == XLINK_OK);
    return 0;
}

int main(void) {
    return fifo_contract() || latest_contract() || pool_contract();
}
