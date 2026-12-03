/**
 * \file            test_snapshot.c
 * \brief           Check authorization, revocation and management recovery
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/management/snapshot.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { READ = 1, WRITE = 2 };

typedef struct {
    xlink_management_t* state;
    const xlink_management_snapshot_t* authorized_plan;
    uint64_t durable;
    unsigned verifications;
    unsigned validations;
    unsigned stores;
    xlink_status_t storage;
} authority_t;

static const xlink_management_node_t nodes[] = {
    {.generation = 5, .domain = 1, .node = 10},
    {.generation = 9, .domain = 1, .node = 20}};
static const xlink_management_endpoint_t endpoints[] = {
    {.address = {.generation = 5, .domain = 1, .node = 10, .endpoint = 11},
     .schema = 15},
    {.address = {.generation = 9, .domain = 1, .node = 20, .endpoint = 21},
     .schema = 15}};

static xlink_management_rule_t rule(uint16_t operation) {
    return (xlink_management_rule_t){.key = {.source = endpoints[0].address,
                                             .target = endpoints[1].address,
                                             .subject = 8,
                                             .association = 3,
                                             .path = 4,
                                             .schema = 15,
                                             .operation = operation,
                                             .kind = 0xa3},
                                     .not_before_us = 100,
                                     .expires_us = 110,
                                     .max_payload = 4,
                                     .requirements = XLINK_MANAGEMENT_ENDPOINT,
                                     .credential_clock = true};
}

static xlink_management_snapshot_t plan(const xlink_management_rule_t* rules,
                                        uint8_t count, uint64_t version,
                                        uint64_t expires) {
    return (xlink_management_snapshot_t){.nodes = nodes,
                                         .endpoints = endpoints,
                                         .rules = rules,
                                         .version = version,
                                         .expires_us = expires,
                                         .node_count = 2,
                                         .endpoint_count = 2,
                                         .rule_count = count};
}

static xlink_status_t verify(void* context,
                             const xlink_management_snapshot_t* candidate,
                             const uint8_t* bytes, size_t size, uint64_t now) {
    authority_t* control = context;
    ++control->verifications;
    uint64_t untouched = 123;
    if (xlink_management_authorize(control->state, NULL, now, &untouched) !=
            XLINK_BUSY ||
        untouched != 123) {
        return XLINK_CORRUPT;
    }
    return candidate == control->authorized_plan && size == 1 && bytes[0] == 42
               ? XLINK_OK
               : XLINK_DENIED;
}

static xlink_status_t validate(void* context,
                               const xlink_management_snapshot_t* candidate) {
    authority_t* control = context;
    ++control->validations;
    for (unsigned i = 0; i < candidate->rule_count; ++i) {
        if (candidate->rules[i].key.path != 4) {
            return XLINK_NO_SPACE;
        }
    }
    return XLINK_OK;
}

static xlink_status_t store(void* context, uint64_t previous, uint64_t next) {
    authority_t* control = context;
    ++control->stores;
    if (previous != control->durable || next <= previous) {
        return XLINK_DENIED;
    }
    if (control->storage != XLINK_BUSY) {
        /* Even an uncertain failure can leave the new watermark durable. */
        control->durable = next;
    }
    return control->storage;
}

int main(void) {
    xlink_management_t state = {0};
    xlink_management_candidate_t observations[1];
    authority_t authority = {
        .state = &state, .durable = 10, .storage = XLINK_OK};
    xlink_management_rule_t unchanged = rule(READ);
    unchanged.requirements = XLINK_MANAGEMENT_TRUSTED_LINK;
    unchanged.key.association = 0;
    unchanged.credential_clock = false;
    unchanged.not_before_us = 0;
    unchanged.expires_us = 100;
    const xlink_management_snapshot_t baseline = plan(&unchanged, 1, 0, 0);
    const xlink_management_config_t config = {.static_snapshot = &baseline,
                                              .candidates = observations,
                                              .verify = verify,
                                              .validate = validate,
                                              .store = store,
                                              .context = &authority,
                                              .recovered_version = 10,
                                              .candidate_max_age_us = 5,
                                              .max_proof_size = 1,
                                              .max_nodes = 2,
                                              .max_endpoints = 2,
                                              .max_rules = 2,
                                              .candidate_count = 1};
    CHECK(xlink_management_init(&state, &config, 1) == XLINK_OK);
    CHECK(authority.validations == 1);

    xlink_management_rule_t rules[] = {rule(READ), rule(WRITE)};
    rules[1].requirements |= XLINK_MANAGEMENT_SOURCE_CLOCK;
    const xlink_management_snapshot_t obsolete = plan(rules, 2, 10, 90);
    const xlink_management_snapshot_t initial = plan(rules, 2, 11, 90);
    const xlink_management_snapshot_t revoke_write = plan(rules, 1, 12, 70);
    const xlink_management_snapshot_t revoke_all = plan(NULL, 0, 13, 95);
    const xlink_management_snapshot_t* retired = &baseline;
    const uint8_t proof[] = {42, 0};
    CHECK(xlink_management_install(&state, &obsolete, proof, 1, 1, &retired) ==
              XLINK_DENIED &&
          retired == &baseline && !authority.verifications);
    CHECK(xlink_management_install(&state, &initial, proof, 2, 1, &retired) ==
              XLINK_NO_SPACE &&
          retired == &baseline && !authority.verifications);
    CHECK(xlink_management_install(&state, &initial, proof, 1, 2, &retired) ==
              XLINK_DENIED &&
          retired == &baseline && authority.verifications == 1);
    authority.authorized_plan = &initial;
    CHECK(xlink_management_install(&state, &initial, proof, 1, 2, &retired) ==
              XLINK_OK &&
          !retired && authority.durable == 11);

    const xlink_management_time_t trustworthy = {.lower_us = 100,
                                                 .upper_us = 109};
    const xlink_management_time_t boundary = {.lower_us = 101, .upper_us = 110};
    xlink_management_request_t pending = {
        .key = rules[1].key,
        .payload_size = 4,
        .credential_time = &trustworthy,
        .protection = XLINK_MANAGEMENT_ENDPOINT | XLINK_MANAGEMENT_SOURCE_CLOCK,
        .scope = XLINK_MANAGEMENT_MANAGED};
    uint64_t version = 0;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
              XLINK_OK &&
          version == 11);
    pending.credential_time = &boundary;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
              XLINK_DENIED &&
          version == 11);
    pending.credential_time = NULL;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    pending.credential_time = &trustworthy;
    pending.protection = XLINK_MANAGEMENT_HOP;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    pending.protection = XLINK_MANAGEMENT_ENDPOINT;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    pending.protection |= XLINK_MANAGEMENT_SOURCE_CLOCK;
    ++pending.key.association;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    --pending.key.association;
    ++pending.key.subject;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    --pending.key.subject;
    ++pending.key.target.generation;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    --pending.key.target.generation;
    ++pending.payload_size;
    CHECK(xlink_management_authorize(&state, &pending, 2, &version) ==
          XLINK_DENIED);
    --pending.payload_size;

    const xlink_management_node_t observed = {
        .node = 10, .domain = 1, .generation = 99};
    const xlink_management_node_t another = {
        .node = 30, .domain = 1, .generation = 1};
    CHECK(xlink_management_observe(&state, &observed, UINT32_MAX, 5, 3) ==
          XLINK_OK);
    CHECK(xlink_management_observe(&state, &another, 0, 5, 4) == XLINK_BUSY);
    xlink_management_candidate_t candidate;
    CHECK(xlink_management_candidate(&state, 0, 4, &candidate) == XLINK_OK &&
          candidate.node.generation == 99 && candidate.expires_us == 8);
    pending.key.source.generation = 99;
    CHECK(xlink_management_authorize(&state, &pending, 4, &version) ==
          XLINK_DENIED);
    pending.key.source = rules[1].key.source;
    CHECK(xlink_management_candidate(&state, 0, 8, &candidate) ==
              XLINK_NOT_FOUND &&
          candidate.node.generation == 99);
    CHECK(xlink_management_observe(&state, &another, 1, 5, 8) == XLINK_OK);

    const xlink_management_node_t duplicate[] = {nodes[0], nodes[0]};
    xlink_management_snapshot_t invalid = revoke_write;
    invalid.nodes = duplicate;
    authority.authorized_plan = &invalid;
    CHECK(xlink_management_install(&state, &invalid, proof, 1, 9, &retired) ==
              XLINK_DUPLICATE &&
          !retired && authority.durable == 11);
    xlink_management_endpoint_t mismatched[] = {endpoints[0], endpoints[1]};
    ++mismatched[1].schema;
    invalid.nodes = nodes;
    invalid.endpoints = mismatched;
    CHECK(xlink_management_install(&state, &invalid, proof, 1, 9, &retired) ==
              XLINK_INVALID &&
          !retired && authority.durable == 11);
    xlink_management_rule_t unavailable_route = rule(READ);
    unavailable_route.key.path = 5;
    invalid.endpoints = endpoints;
    invalid.rules = &unavailable_route;
    CHECK(xlink_management_install(&state, &invalid, proof, 1, 9, &retired) ==
              XLINK_NO_SPACE &&
          !retired && authority.durable == 11);
    CHECK(xlink_management_authorize(&state, &pending, 9, &version) ==
              XLINK_OK &&
          version == 11);

    authority.authorized_plan = &revoke_write;
    authority.storage = XLINK_BUSY;
    CHECK(xlink_management_install(&state, &revoke_write, proof, 1, 10,
                                   &retired) == XLINK_BUSY &&
          !retired && authority.durable == 11);
    authority.storage = XLINK_OK;
    CHECK(xlink_management_install(&state, &revoke_write, proof, 1, 10,
                                   &retired) == XLINK_OK &&
          retired == &initial);
    CHECK(xlink_management_authorize(&state, &pending, 10, &version) ==
              XLINK_DENIED &&
          version == 11);
    pending.key.operation = READ;
    CHECK(xlink_management_authorize(&state, &pending, 10, &version) ==
              XLINK_OK &&
          version == 12);

    authority.authorized_plan = &revoke_all;
    authority.storage = XLINK_IO;
    CHECK(xlink_management_install(&state, &revoke_all, proof, 1, 11,
                                   &retired) == XLINK_IO &&
          retired == &initial && authority.durable == 13);
    const xlink_management_snapshot_t newer = plan(NULL, 0, 14, 96);
    authority.authorized_plan = &newer;
    authority.storage = XLINK_OK;
    unsigned writes = authority.stores;
    CHECK(xlink_management_install(&state, &newer, proof, 1, 11, &retired) ==
              XLINK_DENIED &&
          retired == &initial && authority.stores == writes);
    CHECK(xlink_management_authorize(&state, &pending, 69, &version) ==
              XLINK_OK &&
          version == 12);
    CHECK(xlink_management_authorize(&state, &pending, 70, &version) ==
              XLINK_DENIED &&
          version == 12);
    pending.key = unchanged.key;
    pending.protection = XLINK_MANAGEMENT_TRUSTED_LINK;
    CHECK(xlink_management_authorize(&state, &pending, 70, &version) ==
          XLINK_DENIED);
    pending.scope = XLINK_MANAGEMENT_STATIC;
    CHECK(xlink_management_authorize(&state, &pending, 70, &version) ==
              XLINK_OK &&
          version == 0);
    CHECK(xlink_management_authorize(&state, &pending, 69, &version) ==
          XLINK_INVALID);
    CHECK(xlink_management_close(&state, 70, &retired) == XLINK_OK &&
          retired == &revoke_write);
    CHECK(xlink_management_authorize(&state, &pending, 70, &version) ==
          XLINK_INVALID);

    xlink_management_config_t recovered = config;
    recovered.recovered_version = authority.durable;
    CHECK(xlink_management_init(&state, &recovered, 1) == XLINK_OK);
    authority.authorized_plan = &revoke_all;
    CHECK(xlink_management_install(&state, &revoke_all, proof, 1, 1,
                                   &retired) == XLINK_DENIED &&
          retired == &revoke_write);
    authority.authorized_plan = &newer;
    CHECK(xlink_management_install(&state, &newer, proof, 1, 1, &retired) ==
              XLINK_OK &&
          !retired && authority.durable == 14);
    pending.scope = XLINK_MANAGEMENT_MANAGED;
    CHECK(xlink_management_authorize(&state, &pending, 1, &version) ==
          XLINK_DENIED);
    CHECK(xlink_management_close(&state, 1, &retired) == XLINK_OK &&
          retired == &newer);
    return 0;
}
