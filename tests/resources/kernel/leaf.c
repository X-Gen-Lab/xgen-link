/**
 * \file            leaf.c
 * \brief           Exercise one local Flow in a complete telemetry leaf
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/runtime/kernel.h>

#define FLOW_ID        UINT32_C(70001)
#define NODE_ID        UINT16_C(0x0101)
#define FIRST_SEQUENCE UINT32_C(0x01020304)

static xlink_kernel_t s_kernel;
static xlink_kernel_node_t s_node = {.id = NODE_ID};
static uint8_t s_payload[4];
static xlink_kernel_slot_t s_slot = {.data = s_payload,
                                     .capacity = sizeof(s_payload)};
/* An eight-byte product ingress cell is charged to this image. Its identity
 * and schema are fixed by the local manifest before the owner is called. */
static uint8_t s_ingress[8] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
static uint8_t s_deliveries;

static void adopt(void* context, const xlink_kernel_flow_t* flow,
                  const xlink_kernel_message_t* sample) {
    (void)context;
    if (flow->id != FLOW_ID || flow->traffic_class != XLINK_KERNEL_REALTIME ||
        sample->sequence != FIRST_SEQUENCE || sample->source_generation != 7 ||
        sample->target_generation != 7 || sample->size != sizeof(s_payload) ||
        sample->data[0] != 0x85 || sample->data[1] != 0xff ||
        sample->data[2] != 0x2d || sample->data[3] != 0) {
        s_deliveries = UINT8_MAX;
    } else {
        ++s_deliveries;
    }
}

static const xlink_kernel_flow_t s_flow = {
    .id = FLOW_ID,
    .source = NODE_ID,
    .source_endpoint = 0x40,
    .destination = NODE_ID,
    .destination_endpoint = 0x41,
    .schema = 1,
    .size = sizeof(s_payload),
    .window = 1024,
    .kind = XLINK_KERNEL_SAMPLE,
    .traffic_class = XLINK_KERNEL_REALTIME,
    .receive = adopt,
};
static const xlink_kernel_config_t s_config = {
    .domain = 1,
    .nodes = &s_node,
    .node_count = 1,
    .flows = &s_flow,
    .slots = &s_slot,
    .flow_count = 1,
};

static xlink_status_t submit_ingress(void) {
    uint32_t sequence = (uint32_t)s_ingress[0] | (uint32_t)s_ingress[1] << 8 |
                        (uint32_t)s_ingress[2] << 16 |
                        (uint32_t)s_ingress[3] << 24;
    xlink_kernel_message_t sample = {.source_generation = 7,
                                     .target_generation = 7,
                                     .sequence = sequence,
                                     .data = s_ingress + 4,
                                     .size = sizeof(s_payload)};
    return xlink_kernel_submit(&s_kernel, FLOW_ID, &sample);
}

int main(void) {
    size_t worked;
    if (xlink_kernel_init(&s_kernel, &s_config) != XLINK_OK ||
        xlink_kernel_bind(&s_kernel, NODE_ID, 7) != XLINK_OK ||
        submit_ingress() != XLINK_OK || !xlink_kernel_ready(&s_kernel)) {
        return 1;
    }
    /* The owner can reuse the product input as soon as COPY is admitted. */
    s_ingress[4] = 0;
    if (xlink_kernel_step(&s_kernel, 0, &worked) != XLINK_OK || worked != 0 ||
        s_deliveries != 0 ||
        xlink_kernel_step(&s_kernel, 1, &worked) != XLINK_OK || worked != 1 ||
        s_deliveries != 1 || xlink_kernel_ready(&s_kernel) ||
        submit_ingress() != XLINK_DUPLICATE) {
        return 2;
    }
    ++s_ingress[0];
    if (submit_ingress() != XLINK_OK ||
        xlink_kernel_quiesce(&s_kernel, NODE_ID, 7) != XLINK_OK ||
        xlink_kernel_unbind(&s_kernel, NODE_ID, 7) != XLINK_BUSY ||
        xlink_kernel_step(&s_kernel, 2, &worked) != XLINK_OK || worked != 2 ||
        xlink_kernel_state(&s_kernel, NODE_ID) != XLINK_KERNEL_DRAINED ||
        s_deliveries != 1 ||
        xlink_kernel_unbind(&s_kernel, NODE_ID, 7) != XLINK_OK ||
        xlink_kernel_deinit(&s_kernel) != XLINK_OK) {
        return 3;
    }
    return 0;
}
