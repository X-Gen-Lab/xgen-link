/**
 * \file            main.c
 * \brief           Fabric admission and trace from a generated System Runtime
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_config.h"
#include "xlink_schema.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/codec/canonical.h>
#include <xlink/fabric/evidence.h>
#include <xlink/fabric/lifecycle.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%d: %s\n", __LINE__, #condition);                 \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

enum { CAPACITY = 4, LOCAL_PATH = 1, DEVICE = 1, DOMAIN = 1, BOOT = 1 };

static const uint8_t installed_ir[XLINK_FABRIC_DEPLOYMENT_DIGEST_SIZE] =
    XLINK_FABRIC_SYSTEM_IR_DIGEST_BYTES;

static uint64_t owner_us = 100U;
static const xlink_generated_flow_t* local;
static xlink_system_t system_owner;
static xlink_fabric_flow_t gate;
static xlink_fabric_evidence_t trace;

static struct {
    xlink_fabric_flow_binding_t binding;
    uint64_t expires_us;
    bool queued;
} pending;

static unsigned adopted;
static unsigned rejected;
static xlink_schema_velocity_t last_used;

uint64_t example_clock(void* context) {
    (void)context;
    return owner_us;
}

bool example_idle(void* context, uint64_t now, xlink_exec_window_t* window) {
    (void)context;
    (void)now;
    (void)window;
    return false;
}

xlink_status_t example_unused(void* context, uint64_t now) {
    (void)context;
    (void)now;
    return XLINK_NOT_FOUND;
}

xlink_status_t example_send(void* context,
                            const xlink_canonical_record_t* record,
                            uint64_t deadline_us) {
    (void)context;
    (void)record;
    (void)deadline_us;
    return XLINK_UNSUPPORTED;
}

xlink_status_t example_request(void* context, xlink_delivery_token_t token,
                               const uint8_t* bytes, uint16_t size) {
    (void)context;
    (void)token;
    (void)bytes;
    (void)size;
    return XLINK_UNSUPPORTED;
}

void example_complete(void* context, xlink_delivery_token_t token,
                      xlink_status_t status, uint8_t outcome,
                      const uint8_t* bytes, uint16_t size) {
    (void)context;
    (void)token;
    (void)status;
    (void)outcome;
    (void)bytes;
    (void)size;
}

static xlink_trace_address_t trace_address(xlink_generated_address_t endpoint) {
    return (xlink_trace_address_t){.generation = endpoint.generation,
                                   .domain = endpoint.domain,
                                   .node = endpoint.node,
                                   .endpoint = endpoint.endpoint};
}

void example_adopt(void* context, const xlink_kernel_flow_t* flow,
                   const xlink_kernel_message_t* message) {
    (void)context;
    CHECK(pending.queued && flow->id == local->id && message->expires_us &&
          *message->expires_us == pending.expires_us &&
          message->source_generation == local->source.generation &&
          message->target_generation == local->target.generation);
    const xlink_status_t status = xlink_fabric_flow_check(
        &gate, &pending.binding, *message->expires_us, owner_us);
    uint8_t stage = XLINK_TRACE_ADOPTED;
    if (status == XLINK_OK) {
        xlink_schema_velocity_t velocity;
        CHECK(xlink_schema_velocity_decode(message->data, message->size,
                                           &velocity) == XLINK_OK);
        last_used = velocity;
        ++adopted;
    } else {
        CHECK(status == XLINK_DENIED);
        ++rejected;
        stage = XLINK_TRACE_DROPPED;
    }
    const xlink_trace_event_t event = {.timestamp_us = owner_us,
                                       .serial = message->sequence,
                                       .source = trace_address(local->source),
                                       .target = trace_address(local->target),
                                       .flow_id = local->id,
                                       .detail = (uint32_t)status,
                                       .stage = stage,
                                       .kind = XLINK_CANONICAL_SAMPLE};
    CHECK(xlink_fabric_evidence_emit(&trace, &event, NULL, NULL) == XLINK_OK);
    pending.queued = false;
}

static xlink_fabric_domain_identity_t local_owner(void) {
    return (xlink_fabric_domain_identity_t){
        .boot_incarnation = BOOT,
        .generation = xlink_generated_system.generation,
        .device_id = DEVICE,
        .domain_id = DOMAIN};
}

static bool current_domain(const xlink_fabric_domain_identity_t* candidate) {
    const xlink_fabric_domain_identity_t expected = local_owner();
    return candidate->boot_incarnation == expected.boot_incarnation &&
           candidate->generation == expected.generation &&
           candidate->device_id == expected.device_id &&
           candidate->domain_id == expected.domain_id;
}

static xlink_status_t verify_local(void* context,
                                   const xlink_fabric_flow_evidence_t* evidence,
                                   uint64_t now_us) {
    (void)context;
    const xlink_fabric_flow_binding_t* binding = &evidence->binding;
    if (xlink_system_state(&system_owner) != XLINK_SYSTEM_RUNNING ||
        evidence->observed_us != now_us || !current_domain(&binding->source) ||
        !current_domain(&binding->target) || binding->flow_id != local->id ||
        binding->revision != XLINK_FABRIC_DEPLOYMENT_REVISION ||
        binding->source_node_generation != local->source.generation ||
        binding->target_node_generation != local->target.generation ||
        binding->path_id != LOCAL_PATH || binding->path_generation != BOOT ||
        memcmp(binding->deployment_digest, installed_ir,
               sizeof(installed_ir)) ||
        local->hop_count || local->protection != XLINK_PROTECT_LOCAL) {
        return XLINK_DENIED;
    }
    return XLINK_OK;
}

static xlink_status_t fence_local(void* context,
                                  const xlink_fabric_flow_binding_t* binding) {
    (void)context;
    (void)binding;
    return pending.queued ? XLINK_BUSY : XLINK_OK;
}

static xlink_fabric_flow_evidence_t observation(uint64_t activation) {
    xlink_fabric_flow_evidence_t evidence = {
        .binding = {.source = local_owner(),
                    .target = local_owner(),
                    .revision = XLINK_FABRIC_DEPLOYMENT_REVISION,
                    .activation = activation,
                    .source_node_generation = local->source.generation,
                    .target_node_generation = local->target.generation,
                    .path_generation = BOOT,
                    .flow_id = local->id,
                    .path_id = LOCAL_PATH},
        .observation_id = activation,
        .observed_us = owner_us,
        .expires_us = owner_us + 30000U};
    memcpy(evidence.binding.deployment_digest, installed_ir,
           sizeof(installed_ir));
    return evidence;
}

static xlink_status_t publish(const xlink_fabric_flow_binding_t* binding,
                              const xlink_schema_velocity_t* velocity,
                              uint64_t original_expiry_us) {
    xlink_status_t status =
        xlink_fabric_flow_check(&gate, binding, original_expiry_us, owner_us);
    if (status != XLINK_OK) {
        return status;
    }
    if (pending.queued) {
        return XLINK_BUSY;
    }
    uint8_t bytes[XLINK_SCHEMA_VELOCITY_BYTES];
    status = xlink_schema_velocity_encode(bytes, sizeof(bytes), velocity);
    if (status == XLINK_OK) {
        status = xlink_publish_until(&xlink_generated_application, local->id,
                                     bytes, sizeof(bytes), original_expiry_us);
    }
    if (status == XLINK_OK) {
        pending.binding = *binding;
        pending.expires_us = original_expiry_us;
        pending.queued = true;
    }
    return status;
}

static void dispatch(void) {
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&system_owner, &xlink_generated_poll_budget,
                            &result) == XLINK_OK &&
          result.work_items == 1 && !pending.queued);
}

static void exercise(void) {
    static const xlink_fabric_flow_config_t config = {
        .verify = verify_local,
        .fence = fence_local,
        .max_observation_age_us = 100U,
        .flow_id = XLINK_FLOW_LOCAL_SPEED};
    CHECK(xlink_fabric_flow_init(&gate, &config) == XLINK_OK);
    const xlink_schema_velocity_t first = {.linear = -123, .angular = 45};
    const xlink_schema_velocity_t withdrawn = {.linear = 999, .angular = 99};
    const xlink_schema_velocity_t second = {.linear = -120, .angular = 42};

    const xlink_fabric_flow_evidence_t initial = observation(1U);
    CHECK(publish(&initial.binding, &first, owner_us + 4000U) == XLINK_DENIED);
    CHECK(xlink_fabric_flow_activate(&gate, &initial, owner_us) == XLINK_OK);
    CHECK(publish(&initial.binding, &first, owner_us + 4000U) == XLINK_OK &&
          !adopted);
    ++owner_us;
    dispatch();
    CHECK(adopted == 1U && last_used.linear == first.linear &&
          last_used.angular == first.angular);

    /* This work entered the real runtime, but was withdrawn before the
     * scheduled consumer could adopt it. Retirement needs its final access. */
    owner_us += 10000U;
    const uint64_t original_expiry = owner_us + 4000U;
    CHECK(publish(&initial.binding, &withdrawn, original_expiry) == XLINK_OK);
    CHECK(xlink_fabric_flow_withdraw(&gate, &initial.binding) == XLINK_OK);
    CHECK(xlink_fabric_flow_step(&gate, owner_us) == XLINK_BUSY);
    CHECK(publish(&initial.binding, &withdrawn, original_expiry) ==
          XLINK_DENIED);
    ++owner_us;
    dispatch();
    CHECK(adopted == 1U && rejected == 1U && last_used.linear == first.linear &&
          xlink_fabric_flow_step(&gate, owner_us) == XLINK_OK);

    owner_us = original_expiry;
    const xlink_fabric_flow_evidence_t fresh = observation(2U);
    xlink_fabric_flow_evidence_t stale = fresh;
    stale.binding.activation = initial.binding.activation;
    CHECK(xlink_fabric_flow_activate(&gate, &stale, owner_us) == XLINK_DENIED);
    CHECK(xlink_fabric_flow_activate(&gate, &fresh, owner_us) == XLINK_OK);
    CHECK(xlink_fabric_flow_withdraw(&gate, &initial.binding) == XLINK_DENIED);
    CHECK(publish(&initial.binding, &withdrawn, owner_us + 4000U) ==
          XLINK_DENIED);
    CHECK(publish(&fresh.binding, &withdrawn, original_expiry) ==
          XLINK_TIMEOUT);
    owner_us += 6000U;
    CHECK(publish(&fresh.binding, &second, owner_us + 4000U) == XLINK_OK);
    ++owner_us;
    dispatch();
    CHECK(adopted == 2U && rejected == 1U &&
          last_used.linear == second.linear &&
          last_used.angular == second.angular);

    CHECK(xlink_fabric_flow_withdraw(&gate, &fresh.binding) == XLINK_OK &&
          xlink_fabric_flow_step(&gate, owner_us) == XLINK_OK);
}

static void parse_digest(const char* text, uint8_t* output) {
    const char alphabet[] = "0123456789abcdef";
    CHECK(strlen(text) == 64U);
    for (size_t i = 0U; i < 32U; ++i) {
        const char* hi = strchr(alphabet, text[2U * i]);
        const char* lo = strchr(alphabet, text[2U * i + 1U]);
        CHECK(hi && lo);
        output[i] = (uint8_t)((hi - alphabet) * 16 + (lo - alphabet));
    }
}

static void write_capture(const char* path) {
    const uint16_t count = 3U;
    uint8_t header[XLINK_FABRIC_EVIDENCE_HEADER_BYTES];
    uint8_t record[XLINK_FABRIC_EVIDENCE_RECORD_BYTES];
    CHECK(xlink_fabric_evidence_encode_header(&trace, count, header,
                                              sizeof(header)) == XLINK_OK);
    FILE* file = fopen(path, "wbx");
    CHECK(file && fwrite(header, sizeof(header), 1U, file) == 1U);
    for (uint16_t i = 0U; i < count; ++i) {
        CHECK(xlink_fabric_evidence_read(&trace, record, sizeof(record)) ==
                  XLINK_OK &&
              fwrite(record, sizeof(record), 1U, file) == 1U);
    }
    CHECK(fclose(file) == 0 &&
          xlink_fabric_evidence_deinit(&trace) == XLINK_OK);
}

int main(int argc, char** argv) {
    CHECK(argc == 4);
    for (size_t i = 0U; i < xlink_generated_flow_count; ++i) {
        if (xlink_generated_flows[i].id == XLINK_FLOW_LOCAL_SPEED) {
            local = &xlink_generated_flows[i];
        }
    }
    CHECK(local && local->deadline_us == 4000U && local->period_us == 10000U);
    xlink_fabric_evidence_producer_t producer = {
        .origin = {.generation = local->target.generation,
                   .domain = local->target.domain,
                   .node = local->target.node,
                   .clock_domain = DOMAIN},
        .boot_incarnation = BOOT,
        .domain_generation = xlink_generated_system.generation,
        .id = 1U,
        .role = XLINK_FABRIC_EVIDENCE_APPLICATION};
    parse_digest(argv[2], producer.manifest_sha256);
    parse_digest(argv[3], producer.firmware_sha256);
    xlink_trace_event_t rows[CAPACITY];
    xlink_fabric_evidence_annotation_t annotations[CAPACITY];
    CHECK(xlink_fabric_evidence_init(&trace, rows, annotations, CAPACITY,
                                     &producer) == XLINK_OK);
    CHECK(xlink_system_init(&system_owner, &xlink_generated_system,
                            &xlink_generated_workspace) == XLINK_OK &&
          xlink_system_start(&system_owner) == XLINK_OK);
    exercise();
    CHECK(xlink_system_stop(&system_owner) == XLINK_OK &&
          xlink_system_state(&system_owner) == XLINK_SYSTEM_STOPPED);
    write_capture(argv[1]);
    printf("generated local_speed: adopted=%u withdrawn=%u stale=denied "
           "original_expiry=timeout\n",
           adopted, rejected);
    return EXIT_SUCCESS;
}
