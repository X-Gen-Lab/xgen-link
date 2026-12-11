/**
 * \file            system.c
 * \brief           Serve a generated local Flow through the System executor
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_config.h"
#include "xlink_schema.h"
#include <stdio.h>

#if XLINK_DEPLOYMENT_FORMAT == 3
#include "xlink_fabric_plan.h"
#endif

static uint64_t s_now = 100U;
static unsigned s_adoptions;

uint64_t example_clock(void* context) {
    (void)context;
    return s_now;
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
                            uint64_t expiry) {
    (void)context;
    (void)record;
    (void)expiry;
    return XLINK_UNSUPPORTED;
}

void example_adopt(void* context, const xlink_kernel_flow_t* flow,
                   const xlink_kernel_message_t* message) {
    (void)context;
    xlink_schema_velocity_t velocity;
    if (flow->id == XLINK_FLOW_LOCAL_SPEED &&
        xlink_schema_velocity_decode(message->data, message->size, &velocity) ==
            XLINK_OK &&
        velocity.linear == -123 && velocity.angular == 45) {
        ++s_adoptions;
    }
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

int main(void) {
    xlink_system_t system = {0};
    xlink_exec_result_t result;
    bool local_speed = false;
    for (size_t i = 0; i < xlink_generated_flow_count; ++i) {
        if (xlink_generated_flows[i].id == XLINK_FLOW_LOCAL_SPEED) {
            local_speed = true;
        }
    }
    const xlink_schema_velocity_t sample = {.linear = -123, .angular = 45};
    uint8_t bytes[XLINK_SCHEMA_VELOCITY_BYTES];
    if (xlink_schema_velocity_encode(bytes, sizeof(bytes), &sample) !=
            XLINK_OK ||
        xlink_system_init(&system, &xlink_generated_system,
                          &xlink_generated_workspace) != XLINK_OK ||
        xlink_system_start(&system) != XLINK_OK ||
        (local_speed &&
         xlink_publish_until(&xlink_generated_application,
                             XLINK_FLOW_LOCAL_SPEED, bytes, sizeof(bytes),
                             s_now + 4000U) != XLINK_OK) ||
        s_adoptions != 0U ||
        xlink_system_poll(&system, &xlink_generated_poll_budget, &result) !=
            XLINK_OK ||
        result.work_items != (unsigned)local_speed ||
        s_adoptions != (unsigned)local_speed ||
        xlink_system_stop(&system) != XLINK_OK ||
        xlink_system_state(&system) != XLINK_SYSTEM_STOPPED) {
        return 1;
    }
    printf("generated system: adopted=%u work=%u stopped\n", s_adoptions,
           (unsigned)result.work_items);
#if XLINK_DEPLOYMENT_FORMAT == 3
    puts("system_ir_sha256=" XLINK_FABRIC_SYSTEM_IR_SHA256);
#endif
    return 0;
}
