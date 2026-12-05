/**
 * \file            main.c
 * \brief           Deliver one timed velocity sample between two local nodes
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/runtime/kernel.h>
#if __STDC_HOSTED__
#include <inttypes.h>
#include <stdio.h>
#endif

typedef struct {
    uint64_t now_us;
    uint32_t flow_id;
    uint32_t sequence;
    int32_t linear;
    int32_t angular;
    unsigned adoptions;
} chassis_t;

static uint64_t read_clock(void* context) {
    return ((const chassis_t*)context)->now_us;
}

static int32_t velocity(const uint8_t* data) {
    int32_t raw = (int32_t)data[0] | (int32_t)data[1] << 8;
    return raw >= 32768 ? raw - 65536 : raw;
}

static void adopt(void* context, const xlink_kernel_flow_t* flow,
                  const xlink_kernel_message_t* sample) {
    chassis_t* chassis = context;
    chassis->flow_id = flow->id;
    chassis->sequence = sample->sequence;
    chassis->linear = velocity(sample->data);
    chassis->angular = velocity(sample->data + 2);
    ++chassis->adoptions;
}

int main(void) {
    static chassis_t chassis;
    static xlink_kernel_t kernel;
    static xlink_kernel_node_t nodes[] = {{.id = 0x0101}, {.id = 0x0102}};
    static const xlink_kernel_flow_t flow = {
        .id = 70001,
        .source = 0x0101,
        .source_endpoint = 0x0040,
        .destination = 0x0102,
        .destination_endpoint = 0x0041,
        .schema = 1,
        .size = 4,
        .window = 1024,
        .kind = XLINK_KERNEL_SAMPLE,
        .traffic_class = XLINK_KERNEL_REALTIME,
        .timed = true,
        .receive = adopt,
        .context = &chassis,
    };
    static uint8_t queued[4];
    static uint64_t queued_expiry;
    static xlink_kernel_slot_t slot = {
        .data = queued,
        .capacity = sizeof(queued),
        .expires_us = &queued_expiry,
    };
    static const xlink_kernel_config_t config = {
        .domain = 1,
        .nodes = nodes,
        .node_count = 2,
        .flows = &flow,
        .slots = &slot,
        .flow_count = 1,
        .now = read_clock,
        .clock_context = &chassis,
    };
    if (xlink_kernel_init(&kernel, &config) != XLINK_OK ||
        xlink_kernel_bind(&kernel, flow.source, 7) != XLINK_OK ||
        xlink_kernel_bind(&kernel, flow.destination, 9) != XLINK_OK) {
        return 1;
    }

    uint8_t velocity_bytes[] = {0x85, 0xff, 0x2d, 0x00};
    const uint64_t expires_us = 5000;
    const xlink_kernel_message_t sample = {
        .source_generation = 7,
        .target_generation = 9,
        .sequence = 0x01020304,
        .expires_us = &expires_us,
        .data = velocity_bytes,
        .size = sizeof(velocity_bytes),
    };
    if (xlink_kernel_submit(&kernel, flow.id, &sample) != XLINK_OK ||
        chassis.adoptions != 0) {
        return 2;
    }
    /* The slot owns its copy. The producer can reuse its buffer immediately. */
    memset(velocity_bytes, 0, sizeof(velocity_bytes));
    chassis.now_us = 1200;
    size_t worked;
    if (xlink_kernel_step(&kernel, 1, &worked) != XLINK_OK || worked != 1 ||
        chassis.adoptions != 1 || chassis.flow_id != flow.id ||
        chassis.sequence != sample.sequence || chassis.linear != -123 ||
        chassis.angular != 45) {
        return 3;
    }
#if __STDC_HOSTED__
    printf("flow=%" PRIu32 " sequence=%" PRIu32 " linear=%" PRId32
           " mm/s angular=%" PRId32 " mrad/s\n",
           chassis.flow_id, chassis.sequence, chassis.linear, chassis.angular);
#endif

    /* The destination can retire while the source remains active. */
    if (xlink_kernel_quiesce(&kernel, flow.destination, 9) != XLINK_OK ||
        xlink_kernel_step(&kernel, 1, &worked) != XLINK_OK ||
        xlink_kernel_unbind(&kernel, flow.destination, 9) != XLINK_OK ||
        xlink_kernel_state(&kernel, flow.source) != XLINK_KERNEL_ACTIVE ||
        xlink_kernel_quiesce(&kernel, flow.source, 7) != XLINK_OK ||
        xlink_kernel_step(&kernel, 1, &worked) != XLINK_OK ||
        xlink_kernel_unbind(&kernel, flow.source, 7) != XLINK_OK ||
        xlink_kernel_deinit(&kernel) != XLINK_OK) {
        return 4;
    }
    return 0;
}
