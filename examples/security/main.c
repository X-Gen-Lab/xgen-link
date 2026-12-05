/**
 * \file            main.c
 * \brief           Route and adopt one protected timestamped sample
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xlink/assurance/admission.h>
#include <xlink/network/router.h>
#include <xlink/ports/linux/security.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_assurance_t guard;
    xlink_assurance_observation_t now;
    xlink_status_t last_ingress;
    unsigned delivered;
} endpoint_t;

static xlink_status_t adopt(void* context,
                            const xlink_canonical_record_t* record,
                            uint64_t version, uint64_t now_us) {
    endpoint_t* target = context;
    const uint8_t expected[] = {0x85, 0xff, 0x2d, 0x00};
    if (version != 1 || record->remaining_hops != 0 ||
        record->identity.sequence != 1 ||
        record->payload_size != sizeof(expected) ||
        memcmp(record->payload, expected, sizeof(expected)) ||
        now_us != target->now.local.reading_us) {
        return XLINK_DENIED;
    }
    ++target->delivered;
    return XLINK_OK;
}

static xlink_status_t route_send(void* context, const xlink_router_link_t* link,
                                 uint64_t generation, const uint8_t* bytes,
                                 uint16_t size, uint64_t deadline) {
    endpoint_t* endpoint = context;
    if (link->peer != 2 || generation != 1 ||
        endpoint->now.local.reading_us >= deadline) {
        return XLINK_DENIED;
    }
    endpoint->last_ingress =
        xlink_assurance_ingress(&endpoint->guard, bytes, size, &endpoint->now);
    return endpoint->last_ingress;
}

typedef struct {
    const xlink_management_snapshot_t* const* prepared;
    uint64_t version;
} supervisor_t;

/* The example's local supervisor authorizes two preprovisioned immutable
 * manifests. A remote supervisor must verify proof over the manifest bytes. */
static xlink_status_t approve(void* context,
                              const xlink_management_snapshot_t* candidate,
                              const uint8_t* proof, size_t proof_size,
                              uint64_t now_us) {
    const supervisor_t* supervisor = context;
    (void)now_us;
    if (!proof || proof_size != 1 || proof[0] < 1 || proof[0] > 2) {
        return XLINK_DENIED;
    }
    return candidate == supervisor->prepared[proof[0] - 1U] ? XLINK_OK
                                                            : XLINK_DENIED;
}

static xlink_status_t validate(void* context,
                               const xlink_management_snapshot_t* candidate) {
    (void)context;
    return candidate->rule_count <= 1 ? XLINK_OK : XLINK_NO_SPACE;
}

static xlink_status_t store_version(void* context, uint64_t previous,
                                    uint64_t next) {
    supervisor_t* supervisor = context;
    if (previous != supervisor->version || next <= previous) {
        return XLINK_DENIED;
    }
    supervisor->version = next;
    return XLINK_OK;
}

static int exercise(int dir, xlink_linux_aead_t* provider) {
    const uint8_t fixture_key[32] = {1, 2, 3, 4};
    xlink_security_counter_config_t counter_config = {
        .reserve = xlink_linux_counter_reserve,
        .context = &dir,
        .nonce_prefix = 7,
        .lease_size = 8};
    CHECK(xlink_linux_aead_init(provider, fixture_key,
                                counter_config.key_namespace) == XLINK_OK);
    CHECK(xlink_linux_counter_provision(dir, counter_config.key_namespace, 7,
                                        0) == XLINK_OK);
    xlink_security_direction_t direction = {.aead = &xlink_linux_aead_ops,
                                            .key_context = provider,
                                            .source_generation = 7,
                                            .target_generation = 9,
                                            .subject = 71,
                                            .association = 3,
                                            .nonce_prefix = 7,
                                            .domain = 1,
                                            .source = 1,
                                            .destination = 2,
                                            .source_endpoint = 64,
                                            .destination_endpoint = 65,
                                            .max_record = 128,
                                            .clock_domain = 11,
                                            .kind = XLINK_CANONICAL_SAMPLE,
                                            .traffic_class = 1,
                                            .scope = XLINK_PROTECTED_END,
                                            .require_stamp = true};
    memcpy(direction.key_namespace, counter_config.key_namespace,
           sizeof(direction.key_namespace));
    xlink_security_counter_t counter = {0};
    xlink_security_tx_t tx = {0};
    xlink_security_rx_t rx = {0};
    CHECK(xlink_security_counter_init(&counter, &counter_config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&tx, &direction, &counter) == XLINK_OK);
    CHECK(xlink_security_rx_init(&rx, &direction, 8) == XLINK_OK);
    CHECK(xlink_security_rx_enable(&rx, 0) == XLINK_OK);

    const xlink_management_node_t nodes[] = {
        {.generation = 7, .domain = 1, .node = 1},
        {.generation = 9, .domain = 1, .node = 2}};
    const xlink_management_endpoint_t ports[] = {
        {.address = {.generation = 7, .domain = 1, .node = 1, .endpoint = 64},
         .schema = 1},
        {.address = {.generation = 9, .domain = 1, .node = 2, .endpoint = 65},
         .schema = 1}};
    const xlink_management_rule_t allow = {
        .key = {.source = ports[0].address,
                .target = ports[1].address,
                .subject = 71,
                .association = 3,
                .path = 1,
                .schema = 1,
                .operation = 1,
                .kind = XLINK_CANONICAL_SAMPLE},
        .expires_us = 40000,
        .max_payload = 4,
        .requirements =
            XLINK_MANAGEMENT_ENDPOINT | XLINK_MANAGEMENT_SOURCE_CLOCK,
        .credential_clock = true};
    const xlink_management_snapshot_t plans[] = {
        {.nodes = nodes,
         .endpoints = ports,
         .rules = &allow,
         .version = 1,
         .expires_us = 40000,
         .node_count = 2,
         .endpoint_count = 2,
         .rule_count = 1},
        {.version = 2, .expires_us = 40000}};
    const xlink_management_snapshot_t* prepared[] = {&plans[0], &plans[1]};
    supervisor_t supervisor = {.prepared = prepared};
    const xlink_management_config_t management = {.verify = approve,
                                                  .validate = validate,
                                                  .store = store_version,
                                                  .context = &supervisor,
                                                  .max_proof_size = 1,
                                                  .max_nodes = 2,
                                                  .max_endpoints = 2,
                                                  .max_rules = 1};
    xlink_management_t manager = {0};
    CHECK(xlink_management_init(&manager, &management, 12820) == XLINK_OK);
    const uint8_t grant = 1, revoke = 2;
    const xlink_management_snapshot_t* retired;
    CHECK(xlink_management_install(&manager, &plans[0], &grant, 1, 12820,
                                   &retired) == XLINK_OK);

    xlink_time_clock_t clock = {0};
    const xlink_time_delays_t delays = {.forward_min_us = 700,
                                        .forward_max_us = 900,
                                        .reverse_min_us = 100,
                                        .reverse_max_us = 300};
    const xlink_time_calibration_t capture = {
        .t1 = {.reading_us = 10000, .domain = 11, .epoch = 1},
        .t2 = {.reading_us = 12800, .domain = 12, .epoch = 2},
        .t3 = {.reading_us = 12820, .domain = 12, .epoch = 2},
        .t4 = {.reading_us = 11020, .domain = 11, .epoch = 1},
        .delays = &delays,
        .valid_us = 30000};
    CHECK(xlink_time_calibrate(&clock, &capture) == XLINK_OK);
    uint8_t work[128], queued[4];
    xlink_management_time_t credential_time = {.lower_us = 26849,
                                               .upper_us = 26851};
    endpoint_t target = {
        .now = {.local = {.reading_us = 26850, .domain = 12, .epoch = 2},
                .credential_time = &credential_time}};
    const xlink_assurance_config_t arm = {.rx = &rx,
                                          .management = &manager,
                                          .clock = &clock,
                                          .adopt = adopt,
                                          .adopt_context = &target,
                                          .work = work,
                                          .queue = queued,
                                          .lifetime_us = 5000,
                                          .local_domain = 12,
                                          .local_epoch = 2,
                                          .source_domain = 11,
                                          .work_capacity = sizeof(work),
                                          .queue_capacity = sizeof(queued),
                                          .schema = 1,
                                          .operation = 1,
                                          .path = 1};
    CHECK(xlink_assurance_init(&target.guard, &arm) == XLINK_OK);

    const xlink_router_link_t links[] = {
        {.interface_id = 1, .peer = 1, .max_record = 128, .trusted = true},
        {.interface_id = 2, .peer = 2, .max_record = 128, .trusted = true}};
    xlink_router_link_state_t states[] = {{.generation = 1, .up = true},
                                          {.generation = 1, .up = true}};
    const xlink_router_flow_t flow = {.source_generation = 7,
                                      .id = 1,
                                      .ingress = 1,
                                      .max_residence_us = 800,
                                      .source = 1,
                                      .source_endpoint = 64,
                                      .destination_first = 2,
                                      .destination_last = 2,
                                      .destination_endpoint = 65,
                                      .max_record = 128,
                                      .kind = XLINK_CANONICAL_SAMPLE,
                                      .traffic_class = 1,
                                      .requirements =
                                          XLINK_TRANSPORT_TRUSTED_LINK |
                                          XLINK_TRANSPORT_REQUIRE_AUTH |
                                          XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK};
    const xlink_router_route_t path = {
        .first = 2, .last = 2, .id = 1, .link = 1};
    uint8_t routed[128];
    xlink_router_slot_t slot = {.data = routed, .capacity = sizeof(routed)};
    const xlink_router_config_t plan = {.links = links,
                                        .link_states = states,
                                        .flows = &flow,
                                        .routes = &path,
                                        .slots = &slot,
                                        .send = route_send,
                                        .send_context = &target,
                                        .retry_us = 2,
                                        .domain = 1,
                                        .link_count = 2,
                                        .flow_count = 1,
                                        .route_count = 1,
                                        .slot_count = 1};
    xlink_router_t router = {0};
    uint64_t now = target.now.local.reading_us;
    CHECK(xlink_router_init(&router, &plan, now) == XLINK_OK);

    const uint8_t payload[] = {0x85, 0xff, 0x2d, 0x00};
    xlink_canonical_record_t sample = {.source_generation = 7,
                                       .target_generation = 9,
                                       .identity.sequence = 1,
                                       .payload = payload,
                                       .payload_size = sizeof(payload),
                                       .domain = 1,
                                       .source = 1,
                                       .destination = 2,
                                       .source_endpoint = 64,
                                       .destination_endpoint = 65,
                                       .kind = XLINK_CANONICAL_SAMPLE,
                                       .traffic_class = 1,
                                       .remaining_hops = 1};
    xlink_protected_stamp_t stamp = {.epoch = 1, .reading_us = 20000};
    uint8_t clear[72], cipher[128];
    size_t plain_size, size, worked;
    CHECK(xlink_canonical_encode(&sample, clear, sizeof(clear), &plain_size) ==
          XLINK_OK);
    CHECK(xlink_security_seal(&tx, clear, plain_size, &stamp, cipher,
                              sizeof(cipher), &size) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 1, clear, (uint16_t)plain_size,
                               now + 50, now) == XLINK_DENIED);
    CHECK(xlink_router_ingress(&router, 0, 1, cipher, (uint16_t)size, now + 50,
                               now) == XLINK_OK);
    CHECK(xlink_router_step(&router, now, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(xlink_assurance_step(&target.guard, &target.now) == XLINK_OK);
    CHECK(xlink_assurance_ingress(&target.guard, routed, size, &target.now) ==
          XLINK_DUPLICATE);

    now = 26900;
    target.now.local.reading_us = now;
    credential_time =
        (xlink_management_time_t){.lower_us = now - 1, .upper_us = now + 1};
    sample.identity.sequence = 2;
    CHECK(xlink_canonical_encode(&sample, clear, sizeof(clear), &plain_size) ==
          XLINK_OK);
    CHECK(xlink_security_seal(&tx, clear, plain_size, &stamp, cipher,
                              sizeof(cipher), &size) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 1, cipher, (uint16_t)size, now + 50,
                               now) == XLINK_OK);
    CHECK(xlink_router_step(&router, now, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(target.last_ingress == XLINK_TIMEOUT);
    CHECK(xlink_assurance_step(&target.guard, &target.now) == XLINK_NOT_FOUND);

    stamp.reading_us = 20050;
    CHECK(xlink_security_seal(&tx, clear, plain_size, &stamp, cipher,
                              sizeof(cipher), &size) == XLINK_OK);
    CHECK(xlink_router_ingress(&router, 0, 1, cipher, (uint16_t)size, now + 50,
                               now) == XLINK_OK);
    CHECK(xlink_router_step(&router, now, 1, &worked) == XLINK_OK &&
          worked == 1);
    CHECK(target.last_ingress == XLINK_OK);
    CHECK(xlink_management_install(&manager, &plans[1], &revoke, 1, now,
                                   &retired) == XLINK_OK &&
          retired == &plans[0]);
    CHECK(xlink_assurance_step(&target.guard, &target.now) == XLINK_DENIED);
    CHECK(target.delivered == 1 && !queued[0] && !queued[1] && !queued[2] &&
          !queued[3]);

    CHECK(xlink_security_tx_close(&tx) == XLINK_OK);
    xlink_security_counter_t recovered = {0};
    CHECK(xlink_security_counter_init(&recovered, &counter_config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&tx, &direction, &recovered) == XLINK_OK);
    CHECK(xlink_security_seal(&tx, clear, plain_size, &stamp, cipher,
                              sizeof(cipher), &size) == XLINK_OK);
    xlink_protected_view_t header;
    CHECK(xlink_protected_inspect(cipher, size, &header) == XLINK_OK &&
          header.counter == 8);

    CHECK(xlink_router_stop(&router, now) == XLINK_OK);
    CHECK(xlink_assurance_close(&target.guard) == XLINK_OK);
    CHECK(xlink_security_tx_close(&tx) == XLINK_OK);
    CHECK(xlink_security_rx_close(&rx) == XLINK_OK);
    CHECK(xlink_management_close(&manager, now, &retired) == XLINK_OK);
    puts("sample adopted=1 replay_rejected=1 expired=1 revoked=1 "
         "resumed_counter=8");
    return 0;
}

int main(void) {
    char path[] = "/tmp/xlink-assurance-XXXXXX";
    if (!mkdtemp(path)) {
        return 1;
    }
    DIR* directory = opendir(path);
    int result = 1;
    if (directory) {
        xlink_linux_aead_t provider = {0};
        int dir = dirfd(directory);
        result = exercise(dir, &provider);
        xlink_linux_aead_close(&provider);
        struct dirent* entry;
        while ((entry = readdir(directory)) != NULL) {
            if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
                if (unlinkat(dir, entry->d_name, 0) != 0) {
                    result = 1;
                }
            }
        }
        if (closedir(directory) != 0) {
            result = 1;
        }
    }
    return rmdir(path) == 0 ? result : 1;
}
