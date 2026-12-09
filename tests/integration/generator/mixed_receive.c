/**
 * \file            mixed_receive.c
 * \brief           Adopt the generated AVR role's simulated CAN capture
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_config.h"
#include "xlink_schema.h"
#include <stdio.h>
#include <xlink/codec/compact.h>

static unsigned s_adoptions;

uint64_t example_clock(void* context) {
    (void)context;
    return 100U;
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

void example_adopt(void* context, const xlink_kernel_flow_t* flow,
                   const xlink_kernel_message_t* message) {
    (void)context;
    xlink_schema_velocity_t velocity;
    if (flow->id == XLINK_FLOW_LEAF_SPEED &&
        xlink_schema_velocity_decode(message->data, message->size, &velocity) ==
            XLINK_OK &&
        velocity.linear == -123 && velocity.angular == 45) {
        ++s_adoptions;
    }
}

static bool read_capture(const char* path, uint8_t* bytes, size_t size) {
    FILE* input = fopen(path, "rb");
    if (!input) {
        return false;
    }
    const bool exact = fread(bytes, 1U, size, input) == size &&
                       fgetc(input) == EOF && !ferror(input);
    return fclose(input) == 0 && exact;
}

int main(int argc, char** argv) {
    uint8_t bytes[XLINK_COMPACT_RECORD_SIZE];
    xlink_compact_sample_t sample;
    xlink_system_t system = {0};
    xlink_exec_result_t result;
    if (argc != 2 || !read_capture(argv[1], bytes, sizeof(bytes)) ||
        xlink_compact_decode(bytes, sizeof(bytes), &sample) != XLINK_OK ||
        xlink_generated_flow_count != 1U ||
        xlink_system_init(&system, &xlink_generated_system,
                          &xlink_generated_workspace) != XLINK_OK ||
        xlink_system_start(&system) != XLINK_OK) {
        return 1;
    }
    const xlink_generated_flow_t* flow = &xlink_generated_flows[0];
    const xlink_canonical_record_t record = {
        .domain = flow->source.domain,
        .source = flow->source.node,
        .source_endpoint = flow->source.endpoint,
        .source_generation = flow->source.generation,
        .destination = flow->target.node,
        .destination_endpoint = flow->target.endpoint,
        .target_generation = flow->target.generation,
        .kind = flow->kind,
        .traffic_class = flow->traffic,
        .identity.sequence = sample.sequence,
        .payload = sample.payload,
        .payload_size = XLINK_COMPACT_PAYLOAD_SIZE,
    };
    if (flow->id != XLINK_FLOW_LEAF_SPEED || flow->hop_count != 1U ||
        flow->hops[0].mode != XLINK_HOP_COMPACT ||
        flow->hops[0].can_id != UINT32_C(0x18000123) ||
        xlink_ingress(&xlink_generated_application, &record,
                      example_clock(NULL), NULL) != XLINK_OK ||
        xlink_system_poll(&system, &xlink_generated_poll_budget, &result) !=
            XLINK_OK ||
        result.work_items != 1U || s_adoptions != 1U ||
        xlink_system_stop(&system) != XLINK_OK) {
        return 2;
    }
    puts("generated mixed: Compact sample adopted");
    return 0;
}
