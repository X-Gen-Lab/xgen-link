/**
 * \file            workload.c
 * \brief           Portable Fabric contract workload on MCU ABIs
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/fabric/lifecycle.h>
#include <xlink/fabric/pool.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            return 1;                                                          \
        }                                                                      \
    } while (0)

#define SOURCE_ID                                                              \
    { .boot_incarnation = 2, .generation = 3, .device_id = 1, .domain_id = 1 }
#define TARGET_ID                                                              \
    { .boot_incarnation = 2, .generation = 4, .device_id = 1, .domain_id = 2 }

static bool s_guarded;
static bool s_fenced;
static unsigned s_delivery;
static xlink_fabric_ipc_t s_channel;
static xlink_fabric_ipc_slot_t s_queue_slots[2];
static uint8_t s_queue_payload[2];
static xlink_fabric_pool_t s_pool;
static xlink_fabric_pool_slot_t s_pool_slot;
static uint8_t s_pool_payload[4];
static xlink_fabric_flow_t s_flow;

/* The simulated workload has one scheduled thread. An embedded deployment
 * replaces this guard with its bounded platform-specific owner handoff. */
static bool try_enter(void* context) {
    (void)context;
    if (s_guarded) {
        return false;
    }
    s_guarded = true;
    return true;
}

static void leave(void* context) {
    (void)context;
    s_guarded = false;
}

static xlink_status_t accept(void* context, const xlink_record_t* record) {
    (void)context;
    if (s_guarded || record->size != 1 || record->first_us != 5 ||
        record->deadline_us != 10 || record->data[0] != 23) {
        return XLINK_CORRUPT;
    }
    ++s_delivery;
    return XLINK_OK;
}

static xlink_status_t fence(void* context, uint64_t generation) {
    (void)context;
    if (s_guarded || generation != 9) {
        return XLINK_CORRUPT;
    }
    return s_fenced ? XLINK_OK : XLINK_BUSY;
}

static xlink_status_t last_access(void* context,
                                  const xlink_fabric_pool_lease_t* lease,
                                  xlink_fabric_pool_mode_t mode) {
    if (mode != XLINK_FABRIC_BORROW) {
        return XLINK_INVALID;
    }
    return fence(context, lease->generation);
}

static xlink_status_t verify(void* context,
                             const xlink_fabric_flow_evidence_t* evidence,
                             uint64_t now_us) {
    (void)context;
    return !s_guarded && evidence->binding.path_generation == 9 &&
                   now_us >= evidence->observed_us
               ? XLINK_OK
               : XLINK_DENIED;
}

static xlink_status_t path_fence(void* context,
                                 const xlink_fabric_flow_binding_t* binding) {
    return fence(context, binding->path_generation);
}

static const xlink_fabric_ipc_config_t s_ipc = {
    .source = SOURCE_ID,
    .target = TARGET_ID,
    .sync = {try_enter, leave, NULL},
    .slots = s_queue_slots,
    .payload = s_queue_payload,
    .payload_bytes = sizeof(s_queue_payload),
    .generation = 9,
    .capacity = 2,
    .max_record = 1,
    .mode = XLINK_FABRIC_FIFO};

static const xlink_fabric_pool_config_t s_buffer = {
    .source = SOURCE_ID,
    .target = TARGET_ID,
    .sync = {try_enter, leave, NULL},
    .slots = &s_pool_slot,
    .payload = s_pool_payload,
    .payload_bytes = sizeof(s_pool_payload),
    .generation = 9,
    .last_access = last_access,
    .capacity = 1,
    .block_size = sizeof(s_pool_payload)};

static const xlink_fabric_flow_config_t s_policy = {.verify = verify,
                                                    .fence = path_fence,
                                                    .max_observation_age_us =
                                                        12,
                                                    .flow_id = 5,
                                                    .require_protection = true};

static const xlink_fabric_flow_evidence_t s_admission = {
    .binding = {.source = SOURCE_ID,
                .target = TARGET_ID,
                .revision = 7,
                .activation = 44,
                .source_node_generation = 11,
                .target_node_generation = 17,
                .path_generation = 9,
                .flow_id = 5,
                .path_id = 3,
                .deployment_digest = {11}},
    .observation_id = 91,
    .observed_us = 5,
    .expires_us = 15,
    .protected_path = true};

static int channel_trial(void) {
    xlink_fabric_ipc_sender_t sender = {&s_channel, 9, SOURCE_ID, TARGET_ID};
    xlink_fabric_ipc_receiver_t receiver = {.channel = &s_channel,
                                            .generation = 9,
                                            .source = SOURCE_ID,
                                            .target = TARGET_ID};
    uint8_t sample = 23;
    const xlink_record_t record = {&sample, 1, 5, 10};
    CHECK(xlink_fabric_ipc_init(&s_channel, &s_ipc) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 6) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 7) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 8) == XLINK_BUSY);
    sample = 19;
    CHECK(xlink_fabric_ipc_quiesce(&s_channel, 9) == XLINK_OK);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 8) == XLINK_DENIED);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 9, accept, NULL) == XLINK_OK);
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 10, accept, NULL) ==
          XLINK_TIMEOUT);
    CHECK(s_delivery == 1);
    CHECK(xlink_fabric_ipc_retire(&s_channel, 9, false, fence, NULL) ==
          XLINK_BUSY);
    s_fenced = true;
    CHECK(xlink_fabric_ipc_retire(&s_channel, 9, false, fence, NULL) ==
          XLINK_OK);
    return 0;
}

static int pool_trial(void) {
    xlink_fabric_pool_lease_t reservation, loan;
    uint8_t* bytes;
    xlink_fabric_pool_view_t view;
    s_fenced = false;
    CHECK(xlink_fabric_pool_init(&s_pool, &s_buffer) == XLINK_OK);
    CHECK(xlink_fabric_pool_reserve(&s_pool, 9, &reservation, &bytes) ==
          XLINK_OK);
    bytes[0] = 34;
    CHECK(xlink_fabric_pool_offer(&s_pool, &reservation, XLINK_FABRIC_BORROW, 1,
                                  &loan) == XLINK_OK);
    CHECK(xlink_fabric_pool_take(&s_pool, &loan, &view) == XLINK_OK &&
          view.data[0] == 34 && view.size == 1 && view.writable == NULL);
    CHECK(xlink_fabric_pool_reclaim(&s_pool, &loan, &reservation) ==
          XLINK_BUSY);
    CHECK(xlink_fabric_pool_quiesce(&s_pool, 9) == XLINK_OK);
    CHECK(xlink_fabric_pool_retire(&s_pool, 9, fence, NULL) == XLINK_BUSY);
    s_fenced = true;
    CHECK(xlink_fabric_pool_reclaim(&s_pool, &loan, &reservation) == XLINK_OK);
    CHECK(xlink_fabric_pool_take(&s_pool, &loan, &view) == XLINK_DENIED);
    CHECK(xlink_fabric_pool_cancel(&s_pool, &reservation) == XLINK_OK);
    CHECK(xlink_fabric_pool_retire(&s_pool, 9, fence, NULL) == XLINK_OK);
    return 0;
}

static int flow_trial(void) {
    s_fenced = false;
    CHECK(xlink_fabric_flow_init(&s_flow, &s_policy) == XLINK_OK);
    CHECK(xlink_fabric_flow_activate(&s_flow, &s_admission, 7) == XLINK_OK);
    CHECK(xlink_fabric_flow_check(&s_flow, &s_admission.binding, 12, 11) ==
          XLINK_OK);
    CHECK(xlink_fabric_flow_check(&s_flow, &s_admission.binding, 12, 12) ==
          XLINK_TIMEOUT);
    CHECK(xlink_fabric_flow_check(&s_flow, &s_admission.binding, 18, 15) ==
          XLINK_TIMEOUT);
    CHECK(xlink_fabric_flow_step(&s_flow, 16) == XLINK_BUSY);
    s_fenced = true;
    CHECK(xlink_fabric_flow_step(&s_flow, 16) == XLINK_OK);
    CHECK(xlink_fabric_flow_activate(&s_flow, &s_admission, 16) ==
          XLINK_DENIED);
    return 0;
}

int main(void) {
    return channel_trial() || pool_trial() || flow_trial();
}
