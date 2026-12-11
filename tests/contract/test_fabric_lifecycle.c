/**
 * \file            test_fabric_lifecycle.c
 * \brief           Verify Flow leases, fault closure and re-admission
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/fabric/lifecycle.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%d: %s\n", __LINE__, #condition);                 \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_fabric_flow_t flow;
    uint64_t active;
    unsigned verified;
    unsigned phase;
    unsigned fences;
    unsigned releases;
    bool keep_storage;
    bool unavailable;
    bool rejected;
} fixture_t;

static xlink_status_t verify(void* context,
                             const xlink_fabric_flow_evidence_t* evidence,
                             uint64_t now_us) {
    fixture_t* f = context;
    ++f->verified;
    if (f->rejected || now_us < evidence->observed_us) {
        return XLINK_DENIED;
    }
    if (xlink_fabric_flow_withdraw(&f->flow, &evidence->binding) !=
        XLINK_BUSY) {
        return XLINK_CORRUPT;
    }
    f->active = evidence->binding.activation;
    f->phase = 0;
    return XLINK_OK;
}

static xlink_status_t quiesce(void* context,
                              const xlink_fabric_flow_binding_t* binding) {
    fixture_t* f = context;
    if (binding->activation != f->active || f->phase != 0) {
        return XLINK_CORRUPT;
    }
    f->phase = 1;
    return XLINK_OK;
}

static xlink_status_t drain(void* context,
                            const xlink_fabric_flow_binding_t* binding) {
    fixture_t* f = context;
    if (binding->activation != f->active || f->phase != 1) {
        return XLINK_CORRUPT;
    }
    if (f->unavailable) {
        return XLINK_BUSY;
    }
    f->phase = 2;
    return XLINK_OK;
}

static xlink_status_t fence(void* context,
                            const xlink_fabric_flow_binding_t* binding) {
    fixture_t* f = context;
    ++f->fences;
    if (binding->activation != f->active || f->phase != 2) {
        return XLINK_CORRUPT;
    }
    if (f->keep_storage) {
        return XLINK_IO;
    }
    f->phase = 3;
    return XLINK_OK;
}

static xlink_status_t release(void* context,
                              const xlink_fabric_flow_binding_t* binding) {
    fixture_t* f = context;
    if (binding->activation != f->active || f->phase != 3) {
        return XLINK_CORRUPT;
    }
    ++f->releases;
    f->phase = 4;
    return XLINK_OK;
}

static xlink_fabric_flow_evidence_t first_evidence(void) {
    return (xlink_fabric_flow_evidence_t){
        .binding = {.source = {1, 2, 3, 4},
                    .target = {2, 1, 5, 6},
                    .revision = 11,
                    .activation = 6,
                    .source_node_generation = 3,
                    .target_node_generation = 8,
                    .path_generation = 43,
                    .flow_id = 4,
                    .path_id = 30,
                    .deployment_digest = {4}},
        .observation_id = 91,
        .observed_us = 10,
        .expires_us = 30,
        .protected_path = true};
}

static int admission_and_failover(void) {
    fixture_t f = {.keep_storage = true, .unavailable = true, .rejected = true};
    const xlink_fabric_flow_config_t config = {
        verify, quiesce, drain, fence, release, &f, 5, 4, true};
    const xlink_fabric_flow_evidence_t first = first_evidence();
    xlink_fabric_flow_phase_t phase;
    uint64_t active, wake;
    CHECK(xlink_fabric_flow_init(&f.flow, &config) == XLINK_OK);
    CHECK(xlink_fabric_flow_check(&f.flow, &first.binding, 20, 10) ==
          XLINK_DENIED);
    CHECK(xlink_fabric_flow_activate(&f.flow, &first, 10) == XLINK_DENIED);
    CHECK(
        xlink_fabric_flow_state(&f.flow, &phase, &active, &wake) == XLINK_OK &&
        phase == XLINK_FABRIC_FLOW_CLOSED && active == 0 && wake == UINT64_MAX);

    f.rejected = false;
    CHECK(xlink_fabric_flow_activate(&f.flow, &first, 15) == XLINK_OK);
    CHECK(xlink_fabric_flow_state(&f.flow, &phase, &active, &wake) ==
              XLINK_OK &&
          phase == XLINK_FABRIC_FLOW_ACTIVE && active == 6 && wake == 30);
    CHECK(xlink_fabric_flow_step(&f.flow, 17) == XLINK_NOT_FOUND);
    CHECK(xlink_fabric_flow_check(&f.flow, &first.binding, 20, 19) == XLINK_OK);
    CHECK(xlink_fabric_flow_check(&f.flow, &first.binding, 20, 20) ==
          XLINK_TIMEOUT);
    xlink_fabric_flow_binding_t stale = first.binding;
    --stale.source.boot_incarnation;
    CHECK(xlink_fabric_flow_withdraw(&f.flow, &stale) == XLINK_DENIED);
    CHECK(xlink_fabric_flow_check(&f.flow, &first.binding, 31, 30) ==
          XLINK_TIMEOUT);
    CHECK(xlink_fabric_flow_check(&f.flow, &first.binding, 90, 31) ==
          XLINK_DENIED);
    CHECK(xlink_fabric_flow_step(&f.flow, 31) == XLINK_BUSY && f.phase == 1);
    CHECK(xlink_fabric_flow_step(&f.flow, 31) == XLINK_BUSY && f.fences == 0);
    f.unavailable = false;
    CHECK(xlink_fabric_flow_step(&f.flow, 31) == XLINK_BUSY && f.phase == 2);
    CHECK(xlink_fabric_flow_step(&f.flow, 31) == XLINK_IO && f.fences == 1 &&
          f.releases == 0);

    xlink_fabric_flow_evidence_t backup = first;
    ++backup.binding.activation;
    ++backup.binding.path_id;
    backup.binding.path_generation = 1; /* Scoped to the backup provider. */
    backup.observed_us = 30;
    backup.expires_us = 70;
    CHECK(xlink_fabric_flow_activate(&f.flow, &backup, 31) == XLINK_BUSY);
    f.keep_storage = false;
    CHECK(xlink_fabric_flow_step(&f.flow, 31) == XLINK_BUSY && f.fences == 2);
    CHECK(xlink_fabric_flow_step(&f.flow, 31) == XLINK_OK && f.releases == 1);
    CHECK(xlink_fabric_flow_activate(&f.flow, &first, 31) == XLINK_DENIED);
    backup.protected_path = false;
    CHECK(xlink_fabric_flow_activate(&f.flow, &backup, 31) == XLINK_DENIED);
    backup.protected_path = true;
    ++backup.binding.deployment_digest[0];
    CHECK(xlink_fabric_flow_activate(&f.flow, &backup, 31) == XLINK_DENIED);
    ++backup.binding.revision;
    CHECK(xlink_fabric_flow_activate(&f.flow, &backup, 31) == XLINK_OK);
    CHECK(xlink_fabric_flow_check(&f.flow, &first.binding, 80, 32) ==
          XLINK_DENIED);
    CHECK(xlink_fabric_flow_withdraw(&f.flow, &first.binding) == XLINK_DENIED);
    CHECK(xlink_fabric_flow_check(&f.flow, &backup.binding, 20, 32) ==
          XLINK_TIMEOUT);
    CHECK(xlink_fabric_flow_check(&f.flow, &backup.binding, 80, 32) ==
          XLINK_OK);
    CHECK(xlink_fabric_flow_withdraw(&f.flow, &backup.binding) == XLINK_OK);
    CHECK(xlink_fabric_flow_check(&f.flow, &backup.binding, 80, 32) ==
          XLINK_DENIED);
    return 0;
}

static int clock_failure_retirement(void) {
    fixture_t f = {0};
    const xlink_fabric_flow_config_t config = {.verify = verify,
                                               .fence = fence,
                                               .context = &f,
                                               .max_observation_age_us = 5,
                                               .flow_id = 4};
    const xlink_fabric_flow_evidence_t evidence = first_evidence();
    CHECK(xlink_fabric_flow_init(&f.flow, &config) == XLINK_OK);
    CHECK(xlink_fabric_flow_activate(&f.flow, &evidence, 16) == XLINK_TIMEOUT);
    xlink_fabric_flow_evidence_t fresh = evidence;
    fresh.observed_us = 16;
    CHECK(xlink_fabric_flow_activate(&f.flow, &fresh, 16) == XLINK_OK);
    f.phase = 2; /* No quiesce or drain obligation in this deployment. */
    CHECK(xlink_fabric_flow_check(&f.flow, &fresh.binding, 24, 15) ==
          XLINK_INVALID);
    CHECK(xlink_fabric_flow_step(&f.flow, 14) == XLINK_OK && f.fences == 1);
    CHECK(xlink_fabric_flow_check(&f.flow, &fresh.binding, 24, 17) ==
          XLINK_DENIED);
    return 0;
}

int main(void) {
    return admission_and_failover() || clock_failure_retirement();
}
