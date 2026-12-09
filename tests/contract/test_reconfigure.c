/**
 * \file            test_reconfigure.c
 * \brief           Verify cutover, path admission and generation rejection
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/management/reconfigure.h>
#include <xlink/network/failover.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_management_t* manager;
    xlink_reconfigure_t* change;
    const xlink_management_snapshot_t* published;
    uint64_t watermark;
    xlink_status_t stored;
    bool allowed;
    bool fenced;
    bool borrowed;
    bool witness_error;
    unsigned closes;
    unsigned drains;
    unsigned publishes;
} control_t;

static xlink_status_t authenticate(void* context,
                                   const xlink_management_snapshot_t* plan,
                                   const uint8_t* proof, size_t size,
                                   uint64_t now) {
    control_t* control = context;
    if (xlink_management_check(control->manager, plan, proof, size, now) !=
        XLINK_BUSY) {
        control->witness_error = true;
    }
    return size == 1U && proof[0] == 42U && control->allowed ? XLINK_OK
                                                             : XLINK_DENIED;
}

static xlink_status_t validate(void* context,
                               const xlink_management_snapshot_t* plan) {
    (void)context;
    (void)plan;
    return XLINK_OK;
}

static xlink_status_t persist(void* context, uint64_t previous, uint64_t next) {
    control_t* control = context;
    if (previous != control->watermark || next <= previous) {
        return XLINK_CORRUPT;
    }
    if (control->stored != XLINK_BUSY) {
        control->watermark = next;
    }
    return control->stored;
}

static xlink_status_t close_gate(void* context, uint64_t now) {
    control_t* control = context;
    if (xlink_reconfigure_cancel(control->change) != XLINK_BUSY ||
        xlink_management_check(control->manager, NULL, NULL, 0, now) !=
            XLINK_BUSY) {
        control->witness_error = true;
    }
    ++control->closes;
    control->fenced = true;
    return control->closes == 1U ? XLINK_BUSY : XLINK_OK;
}

static xlink_status_t drain_gate(void* context, uint64_t now) {
    control_t* control = context;
    (void)now;
    ++control->drains;
    if (!control->fenced) {
        control->witness_error = true;
    }
    return control->borrowed ? XLINK_BUSY : XLINK_OK;
}

static void publish(void* context, const xlink_management_snapshot_t* plan,
                    uint64_t now) {
    control_t* control = context;
    (void)now;
    if (!control->fenced || control->borrowed ||
        plan != control->manager->active) {
        control->witness_error = true;
    }
    control->fenced = false;
    control->published = plan;
    ++control->publishes;
}

static int configuration_cutover(void) {
    xlink_management_t manager = {0};
    xlink_reconfigure_t change = {0};
    xlink_reconfigure_t concurrent = {0};
    control_t control = {
        .manager = &manager, .change = &change, .allowed = true};
    const xlink_management_config_t authority = {.verify = authenticate,
                                                 .validate = validate,
                                                 .store = persist,
                                                 .context = &control,
                                                 .max_proof_size = 1,
                                                 .max_nodes = 1};
    const xlink_reconfigure_ops_t ops = {.close = close_gate,
                                         .drain = drain_gate,
                                         .publish = publish,
                                         .context = &control};
    const xlink_management_node_t first_node = {
        .generation = 7, .domain = 1, .node = 5};
    const xlink_management_node_t new_node = {
        .generation = 8, .domain = 1, .node = 5};
    const xlink_management_snapshot_t first = {
        .nodes = &first_node, .node_count = 1, .version = 1, .expires_us = 60};
    const xlink_management_snapshot_t second = {
        .nodes = &new_node, .node_count = 1, .version = 2, .expires_us = 60};
    const xlink_management_snapshot_t stale = {
        .nodes = &first_node, .node_count = 1, .version = 3, .expires_us = 60};
    const xlink_management_snapshot_t third = {
        .nodes = &new_node, .node_count = 1, .version = 3, .expires_us = 60};
    const xlink_management_snapshot_t expiring = {
        .nodes = &new_node, .node_count = 1, .version = 3, .expires_us = 19};
    const uint8_t proof = 42;
    const uint8_t unknown = 43;
    const xlink_management_snapshot_t* removed = NULL;
    xlink_reconfigure_result_t result = {.retired = &first, .version = 99};

    CHECK(xlink_management_init(&manager, &authority, 0) == XLINK_OK);
    CHECK(xlink_management_install(&manager, &first, &proof, 1, 0, &removed) ==
          XLINK_OK);
    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &second, &unknown, 1,
                                  1) == XLINK_DENIED);
    CHECK(!control.fenced && !control.closes && control.watermark == 1);
    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &second, &proof, 1,
                                  1) == XLINK_OK);
    CHECK(manager.active == &first && control.watermark == 1);
    CHECK(xlink_reconfigure_begin(&concurrent, &manager, &ops, &second, &proof,
                                  1, 1) == XLINK_BUSY);
    CHECK(xlink_management_install(&manager, &second, &proof, 1, 1, &removed) ==
              XLINK_BUSY &&
          !removed);
    CHECK(xlink_management_close(&manager, 1, &removed) == XLINK_BUSY &&
          !removed);
    CHECK(xlink_reconfigure_step(&change, 2, &result) == XLINK_BUSY &&
          result.version == 99);
    CHECK(xlink_reconfigure_cancel(&change) == XLINK_OK);
    CHECK(xlink_reconfigure_step(&change, 3, &result) == XLINK_BUSY &&
          control.closes == 2);
    control.borrowed = true;
    CHECK(xlink_reconfigure_step(&change, 4, &result) == XLINK_BUSY &&
          !control.publishes && control.fenced);
    control.borrowed = false;
    CHECK(xlink_reconfigure_step(&change, 5, &result) == XLINK_BUSY);
    CHECK(xlink_reconfigure_step(&change, 6, &result) == XLINK_CANCELLED);
    CHECK(control.published == &first && control.publishes == 1 &&
          result.version == 1 && !result.retired && !result.gate_closed);

    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &second, &proof, 1,
                                  7) == XLINK_OK);
    CHECK(xlink_reconfigure_step(&change, 8, &result) == XLINK_BUSY);
    CHECK(xlink_reconfigure_step(&change, 9, &result) == XLINK_BUSY);
    control.allowed = false;
    CHECK(xlink_reconfigure_step(&change, 10, &result) == XLINK_DENIED &&
          result.version == 1);
    CHECK(control.publishes == 2 && control.published == &first &&
          control.watermark == 1);
    control.allowed = true;
    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &second, &proof, 1,
                                  11) == XLINK_OK);
    CHECK(xlink_reconfigure_step(&change, 12, &result) == XLINK_BUSY);
    CHECK(xlink_reconfigure_step(&change, 13, &result) == XLINK_BUSY);
    control.stored = XLINK_BUSY;
    CHECK(xlink_reconfigure_step(&change, 14, &result) == XLINK_BUSY &&
          control.publishes == 2 && control.watermark == 1);
    control.stored = XLINK_OK;
    CHECK(xlink_reconfigure_step(&change, 15, &result) == XLINK_OK &&
          result.retired == &first && result.version == 2);
    CHECK(control.watermark == 2 && control.publishes == 3 &&
          control.published == &second);
    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &stale, &proof, 1,
                                  16) == XLINK_DENIED);
    CHECK(control.watermark == 2 && control.publishes == 3);

    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &expiring, &proof, 1,
                                  17) == XLINK_OK);
    CHECK(xlink_reconfigure_step(&change, 18, &result) == XLINK_BUSY);
    control.borrowed = true;
    CHECK(xlink_reconfigure_step(&change, 19, &result) == XLINK_BUSY &&
          control.fenced);
    control.borrowed = false;
    CHECK(xlink_reconfigure_step(&change, 20, &result) == XLINK_BUSY);
    CHECK(xlink_reconfigure_step(&change, 21, &result) == XLINK_TIMEOUT &&
          !result.gate_closed);
    CHECK(control.watermark == 2 && control.publishes == 4 &&
          control.published == &second);

    CHECK(xlink_reconfigure_begin(&change, &manager, &ops, &third, &proof, 1,
                                  22) == XLINK_OK);
    CHECK(xlink_reconfigure_step(&change, 23, &result) == XLINK_BUSY);
    CHECK(xlink_reconfigure_step(&change, 24, &result) == XLINK_BUSY);
    control.stored = XLINK_IO;
    CHECK(xlink_reconfigure_step(&change, 25, &result) == XLINK_IO &&
          result.gate_closed);
    CHECK(control.watermark == 3 && manager.update_blocked &&
          manager.active == &second && control.fenced);
    CHECK(xlink_reconfigure_cancel(&change) == XLINK_DENIED);
    CHECK(xlink_reconfigure_retire(&change, 26) == XLINK_OK && control.fenced);
    CHECK(!control.witness_error && control.publishes == 4);
    return 0;
}

typedef struct {
    xlink_status_t drain;
    bool trust;
    xlink_status_t report;
    xlink_canonical_record_t record;
    uint64_t sent_generation;
    uint64_t deadline;
    unsigned calls;
    unsigned checks;
} route_t;

static xlink_status_t
route_verify(void* context, const xlink_router_config_t* config, uint8_t link,
             const xlink_path_evidence_t* evidence, uint64_t now) {
    route_t* r = context;
    (void)now;
    ++r->checks;
    return r->trust && link == 1U &&
                   config->links[link].max_record == evidence->max_record &&
                   evidence->observation_id == 81U
               ? XLINK_OK
               : XLINK_DENIED;
}

static xlink_status_t driver_drain(void* context, uint8_t link,
                                   uint64_t generation, uint64_t now) {
    const route_t* r = context;
    (void)link;
    (void)generation;
    (void)now;
    return r->drain;
}

static xlink_status_t send(void* context, const xlink_router_link_t* link,
                           uint64_t generation, const uint8_t* data,
                           uint16_t size, uint64_t deadline) {
    route_t* r = context;
    if (link->interface_id != 2U) {
        return XLINK_CORRUPT;
    }
    ++r->calls;
    r->sent_generation = generation;
    r->deadline = deadline;
    return xlink_canonical_decode(data, size, &r->record);
}

static void route_report(void* context, uint32_t flow, uint8_t link,
                         uint16_t node, xlink_status_t status) {
    route_t* r = context;
    (void)flow;
    (void)link;
    (void)node;
    r->report = status;
}

static int routed_failover(void) {
    xlink_router_t router = {0};
    xlink_path_t primary = {0};
    xlink_path_t backup = {0};
    route_t witness = {.drain = XLINK_BUSY};
    const xlink_router_link_t links[] = {
        {.interface_id = 1, .peer = 1, .max_record = 96, .trusted = true},
        {.interface_id = 2, .peer = 2, .max_record = 96, .trusted = true},
        {.interface_id = 3, .peer = 3, .max_record = 96, .trusted = true}};
    xlink_router_link_state_t states[] = {{.generation = 1, .up = true},
                                          {.generation = 1},
                                          {.generation = 1, .up = true}};
    const xlink_router_flow_t flow = {.source_generation = 5,
                                      .id = 1001,
                                      .ingress = UINT32_C(1) << 2,
                                      .max_residence_us = 100,
                                      .source = 10,
                                      .source_endpoint = 11,
                                      .destination_first = 20,
                                      .destination_last = 20,
                                      .destination_endpoint = 21,
                                      .max_record = 96,
                                      .kind = XLINK_CANONICAL_REQUEST,
                                      .traffic_class = 2,
                                      .requirements =
                                          XLINK_TRANSPORT_TRUSTED_LINK};
    const xlink_router_route_t routes[] = {{.id = 3, .link = 0, .cost = 1},
                                           {.id = 4, .link = 1, .cost = 2}};
    uint8_t copied[96];
    xlink_router_slot_t slot = {.data = copied, .capacity = sizeof(copied)};
    const xlink_router_config_t routing = {.links = links,
                                           .link_states = states,
                                           .flows = &flow,
                                           .routes = routes,
                                           .slots = &slot,
                                           .send = send,
                                           .send_context = &witness,
                                           .report = route_report,
                                           .report_context = &witness,
                                           .retry_us = 1,
                                           .domain = 1,
                                           .link_count = 3,
                                           .flow_count = 1,
                                           .route_count = 2,
                                           .slot_count = 1};
    const xlink_path_config_t path0 = {.router = &router,
                                       .verify = route_verify,
                                       .drain = driver_drain,
                                       .context = &witness,
                                       .max_observation_age_us = 8,
                                       .link = 0};
    const xlink_path_config_t path1 = {.router = &router,
                                       .verify = route_verify,
                                       .drain = driver_drain,
                                       .context = &witness,
                                       .max_observation_age_us = 8,
                                       .link = 1};
    const uint8_t payload[] = {0x44, 0x55};
    const xlink_canonical_record_t original = {.source_generation = 5,
                                               .target_generation = 6,
                                               .identity.rpc = {10, 5, 9},
                                               .payload = payload,
                                               .payload_size = sizeof(payload),
                                               .domain = 1,
                                               .source = 10,
                                               .destination = 20,
                                               .source_endpoint = 11,
                                               .destination_endpoint = 21,
                                               .kind = XLINK_CANONICAL_REQUEST,
                                               .traffic_class = 2,
                                               .remaining_hops = 2};
    uint8_t wire[96];
    size_t written;
    size_t worked = 0;
    uint64_t generation;
    uint64_t wake;
    xlink_path_phase_t phase;
    CHECK(xlink_canonical_encode(&original, wire, sizeof(wire), &written) ==
          XLINK_OK);
    uint16_t size = (uint16_t)written;
    CHECK(xlink_router_init(&router, &routing, 0) == XLINK_OK);
    CHECK(xlink_path_init(&primary, &path0, 0) == XLINK_OK &&
          xlink_path_init(&backup, &path1, 0) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 40, 0) == XLINK_OK);
    CHECK(xlink_path_fail(&primary, 1, 1) == XLINK_OK &&
          xlink_path_step(&primary, 1) == XLINK_BUSY);
    CHECK(xlink_router_step(&router, 2, 1, &worked) == XLINK_OK &&
          worked == 1 && witness.report == XLINK_DENIED && !witness.calls);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 40, 2) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_path_probe(&backup, 2, 3) == XLINK_OK);
    xlink_path_evidence_t evidence = {.generation = 2,
                                      .observation_id = 81,
                                      .observed_us = 3,
                                      .expires_us = 32,
                                      .service_us = 4,
                                      .max_record = 96};
    CHECK(xlink_path_admit(&backup, &evidence, 3) == XLINK_DENIED);
    witness.trust = true;
    CHECK(xlink_path_admit(&backup, &evidence, 4) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 40, 4) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_path_activate(&backup, 11) == XLINK_TIMEOUT);
    evidence.observed_us = 11;
    CHECK(xlink_path_admit(&backup, &evidence, 11) == XLINK_OK);
    CHECK(xlink_path_activate(&backup, 12) == XLINK_OK && witness.checks == 4);
    CHECK(xlink_path_state(&backup, &phase, &generation, &wake) == XLINK_OK &&
          phase == XLINK_PATH_ACTIVE && generation == 2 && wake == 32);
    CHECK(xlink_path_fail(&backup, 1, 12) == XLINK_DENIED && states[1].up);
    CHECK(xlink_router_ingress(&router, 1, 1, wire, size, 40, 13) ==
          XLINK_DENIED);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 17, 13) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 40, 14) == XLINK_OK);
    CHECK(xlink_router_step(&router, 15, 1, &worked) == XLINK_OK &&
          worked == 1 && witness.calls == 1);
    CHECK(witness.sent_generation == 2 && witness.deadline == 32 &&
          witness.record.remaining_hops == 1);
    CHECK(witness.record.identity.rpc.message_id == 10 &&
          witness.record.identity.rpc.requester_generation == 5 &&
          witness.record.identity.rpc.transaction_id == 9);
    CHECK(witness.record.source_generation == 5 &&
          witness.record.target_generation == 6);
    CHECK(witness.record.payload_size == sizeof(payload) &&
          !memcmp(witness.record.payload, payload, sizeof(payload)));
    witness.drain = XLINK_IO;
    CHECK(xlink_path_step(&primary, 16) == XLINK_IO &&
          xlink_path_deinit(&primary) == XLINK_BUSY);
    witness.drain = XLINK_OK;
    CHECK(xlink_path_step(&primary, 17) == XLINK_OK &&
          xlink_path_deinit(&primary) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 30, 24) == XLINK_OK);
    CHECK(xlink_router_step(&router, 26, 1, &worked) == XLINK_OK &&
          worked == 1 && witness.calls == 1 && witness.report == XLINK_TIMEOUT);
    CHECK(xlink_router_ingress(&router, 2, 1, wire, size, 40, 32) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_path_step(&backup, 32) == XLINK_BUSY);
    CHECK(xlink_path_step(&backup, 32) == XLINK_OK);
    CHECK(xlink_path_probe(&backup, 3, 33) == XLINK_OK &&
          xlink_path_fail(&backup, 3, 33) == XLINK_OK);
    CHECK(xlink_path_step(&backup, 34) == XLINK_OK &&
          xlink_path_deinit(&backup) == XLINK_OK);
    CHECK(xlink_path_init(&backup, &path1, 34) == XLINK_OK);
    CHECK(xlink_path_probe(&backup, 3, 34) == XLINK_DENIED);
    CHECK(xlink_path_deinit(&backup) == XLINK_OK &&
          xlink_router_stop(&router, 34) == XLINK_OK);
    return 0;
}

int main(void) {
    return configuration_cutover() || routed_failover();
}
