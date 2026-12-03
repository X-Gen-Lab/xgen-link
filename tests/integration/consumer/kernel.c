/**
 * \file            kernel.c
 * \brief           Consume the relocated kernel from standalone C or C++
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/runtime/kernel.h>

static xlink_kernel_t s_kernel;
static xlink_kernel_node_t s_node;
static xlink_kernel_flow_t s_flow;
static xlink_kernel_slot_t s_slot;
static xlink_kernel_config_t s_config;
static unsigned s_received;

static void receive(void* context, const xlink_kernel_flow_t* flow,
                    const xlink_kernel_message_t* message) {
    if (context == &s_received && flow == &s_flow && message->size == 0 &&
        message->source_generation == 1 && message->target_generation == 1) {
        ++s_received;
    }
}

int main(void) {
    s_node.id = 1;
    s_flow.id = 1;
    s_flow.source = 1;
    s_flow.destination = 1;
    s_flow.source_endpoint = 1;
    s_flow.destination_endpoint = 2;
    s_flow.schema = 1;
    s_flow.kind = XLINK_KERNEL_SAMPLE;
    s_flow.window = 1;
    s_flow.receive = receive;
    s_flow.context = &s_received;
    s_config.domain = 1;
    s_config.nodes = &s_node;
    s_config.node_count = 1;
    s_config.flows = &s_flow;
    s_config.slots = &s_slot;
    s_config.flow_count = 1;
    const xlink_kernel_config_t* owners[] = {&s_config};
    if (xlink_kernel_check_partition(owners, 1) != XLINK_OK ||
        xlink_kernel_init(&s_kernel, &s_config) != XLINK_OK ||
        xlink_kernel_bind(&s_kernel, s_node.id, 1) != XLINK_OK) {
        return 1;
    }
    static xlink_kernel_message_t message;
    message.source_generation = 1;
    message.target_generation = 1;
    size_t worked = 0;
    if (xlink_kernel_submit(&s_kernel, s_flow.id, &message) != XLINK_OK ||
        s_received != 0 ||
        xlink_kernel_step(&s_kernel, 1, &worked) != XLINK_OK || worked != 1 ||
        s_received != 1) {
        return 2;
    }
    return 0;
}
