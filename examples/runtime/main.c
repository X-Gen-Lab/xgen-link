/**
 * \file            main.c
 * \brief           Publish through a static application runtime
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/xlink.h>

static void adopt(void* context, const xlink_kernel_flow_t* flow,
                  const xlink_kernel_message_t* message) {
    (void)flow;
    *(uint8_t*)context = message->data[0];
}

int main(void) {
    enum { TEMPERATURE = 1 };

    static xlink_t runtime;
    static uint8_t reading, mailbox;
    static uint32_t sequences[1];
    static xlink_kernel_node_t nodes[] = {{.id = 1}, {.id = 2}};
    static const uint64_t generations[] = {1, 1};
    static const xlink_kernel_flow_t flow = {
        .id = TEMPERATURE,
        .source = 1,
        .source_endpoint = 1,
        .destination = 2,
        .destination_endpoint = 1,
        .schema = 1,
        .size = 1,
        .window = 16,
        .kind = XLINK_KERNEL_SAMPLE,
        .traffic_class = XLINK_KERNEL_REALTIME,
        .receive = adopt,
        .context = &reading,
    };
    static xlink_kernel_slot_t slot = {.data = &mailbox, .capacity = 1};
    static const xlink_kernel_config_t kernel = {
        .domain = 1,
        .nodes = nodes,
        .node_count = 2,
        .flows = &flow,
        .slots = &slot,
        .flow_count = 1,
    };
    static const xlink_config_t deployment = {.kernel = &kernel,
                                              .node_generations = generations,
                                              .sample_sequences = sequences};
    uint8_t sample = 23;
    size_t worked;
    if (xlink_init(&runtime, &deployment) != XLINK_OK ||
        xlink_publish(&runtime, TEMPERATURE, &sample, sizeof(sample)) !=
            XLINK_OK ||
        xlink_step(&runtime, 1, &worked) != XLINK_OK || worked != 1 ||
        reading != sample || xlink_deinit(&runtime) != XLINK_OK) {
        return 1;
    }
    printf("sample=%u work=%zu\n", (unsigned)reading, worked);
    return 0;
}
