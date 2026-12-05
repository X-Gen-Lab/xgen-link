/**
 * \file            owner.c
 * \brief           Deliver two queued OS events on one runtime owner
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "owner.h"

#include <xlink/runtime/kernel.h>

static void accept(void* context, const xlink_kernel_flow_t* flow,
                   const xlink_kernel_message_t* sample) {
    uint8_t* received = context;
    if (sample->size == 1 && sample->sequence == flow->id) {
        *received = sample->data[0];
    }
}

int owner_run(owner_wait_fn wait, void* context) {
    xlink_kernel_t kernel = {0};
    xlink_kernel_node_t nodes[] = {{.id = 10}, {.id = 11}};
    xlink_kernel_flow_t flows[2];
    xlink_kernel_slot_t slots[2];
    uint8_t queued[2], received[2] = {0};
    for (unsigned i = 0; i < 2; ++i) {
        flows[i] = (xlink_kernel_flow_t){.id = i + 1U,
                                         .source = nodes[i].id,
                                         .destination = nodes[1U - i].id,
                                         .source_endpoint = 1,
                                         .destination_endpoint = 1,
                                         .schema = 1,
                                         .size = 1,
                                         .window = 1,
                                         .kind = XLINK_KERNEL_SAMPLE,
                                         .receive = accept,
                                         .context = &received[i]};
        slots[i] = (xlink_kernel_slot_t){.data = &queued[i], .capacity = 1};
    }
    const xlink_kernel_config_t config = {.domain = 1,
                                          .nodes = nodes,
                                          .node_count = 2,
                                          .flows = flows,
                                          .slots = slots,
                                          .flow_count = 2};
    if (xlink_kernel_init(&kernel, &config) != XLINK_OK ||
        xlink_kernel_bind(&kernel, nodes[0].id, 1) != XLINK_OK ||
        xlink_kernel_bind(&kernel, nodes[1].id, 1) != XLINK_OK) {
        return 1;
    }

    size_t worked;
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t event = wait(context, 1000);
        if (event != flows[i].id) {
            break;
        }
        const xlink_kernel_message_t sample = {.source_generation = 1,
                                               .target_generation = 1,
                                               .sequence = event,
                                               .data = &event,
                                               .size = 1};
        if (xlink_kernel_submit(&kernel, flows[i].id, &sample) != XLINK_OK) {
            break;
        }
        /* Only this task touches the runtime. The event mailbox and the
         * protocol slot own separate copies. */
        event = 0;
        if (xlink_kernel_step(&kernel, 1, &worked) != XLINK_OK || worked != 1 ||
            received[i] != flows[i].id) {
            break;
        }
    }
    if (xlink_kernel_quiesce(&kernel, nodes[0].id, 1) != XLINK_OK ||
        xlink_kernel_quiesce(&kernel, nodes[1].id, 1) != XLINK_OK ||
        xlink_kernel_step(&kernel, 4, &worked) != XLINK_OK ||
        xlink_kernel_unbind(&kernel, nodes[0].id, 1) != XLINK_OK ||
        xlink_kernel_unbind(&kernel, nodes[1].id, 1) != XLINK_OK ||
        xlink_kernel_deinit(&kernel) != XLINK_OK) {
        return 1;
    }
    return received[0] == 1 && received[1] == 2 ? 0 : 1;
}
