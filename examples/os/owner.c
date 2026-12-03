/**
 * \file            owner.c
 * \brief           Static multi-node runtime activated by copied kernel events
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "owner.h"

#include <xlink/executor.h>

typedef struct {
    uint16_t id;
    uint16_t peer;
    uint8_t value;
    bool delivered;
} local_node_t;

static xlink_status_t accept_sample(void* context, const xlink_msg_t* msg,
                                    uint32_t now_ms) {
    (void)now_ms;
    local_node_t* node = context;
    if (msg->source != node->peer || msg->destination != node->id ||
        msg->type != XLINK_DATA || msg->port != 0x120U ||
        msg->payload_len != 1U || msg->payload[0] != node->value ||
        node->delivered) {
        return XLINK_INVALID;
    }
    node->delivered = true;
    return XLINK_OK;
}

int owner_run(owner_storage_t* storage, uint32_t (*clock_ms)(void),
              owner_wait_fn wait, void* context) {
    local_node_t first = {.id = 10, .peer = 11, .value = 2};
    local_node_t second = {.id = 11, .peer = 10, .value = 1};
    const xlink_node_config_t nodes[] = {
        {.id = 10, .session = 71, .receive = accept_sample, .context = &first},
        {.id = 11, .session = 72, .receive = accept_sample, .context = &second},
    };
    const xlink_queue_class_t queues[] = {{.packet_size = 64, .count = 2}};
    const xlink_runtime_config_t config = {.nodes = nodes,
                                           .node_count = 2,
                                           .queues = queues,
                                           .queue_class_count = 1};
    size_t bytes, alignment;
    xlink_runtime_t* runtime;
    if (xlink_runtime_requirements(&config, &bytes, &alignment) != XLINK_OK ||
        bytes > sizeof(storage->runtime) ||
        alignment > _Alignof(owner_storage_t) ||
        xlink_runtime_init(&config, storage->runtime, sizeof(storage->runtime),
                           &runtime) != XLINK_OK) {
        return 1;
    }
    xlink_executor_t executor;
    xlink_status_t status = xlink_executor_init(&executor, runtime, NULL, 0);
    uint32_t start = clock_ms();
    while (status == XLINK_OK && (!first.delivered || !second.delivered)) {
        uint32_t now = clock_ms();
        uint32_t elapsed = now - start;
        if (elapsed >= 1000U) {
            status = XLINK_TIMEOUT;
            break;
        }
        size_t used;
        status = xlink_executor_step(&executor, now, 4, &used);
        if (status != XLINK_OK || (first.delivered && second.delivered)) {
            break;
        }
        uint32_t delay = 1000U - elapsed;
        uint32_t next;
        if (xlink_executor_deadline(&executor, now, &next) && next < delay) {
            delay = next;
        }
        uint8_t value = wait(context, delay);
        if (value != 0U) {
            if (value != 1U && value != 2U) {
                status = XLINK_INVALID;
                break;
            }
            const xlink_msg_t msg = {.type = XLINK_DATA,
                                     .hops = 1,
                                     .priority = 2,
                                     .source = value == 1U ? 10U : 11U,
                                     .destination = value == 1U ? 11U : 10U,
                                     .session = value == 1U ? 71U : 72U,
                                     .port = 0x120U,
                                     .sequence = value,
                                     .payload = &value,
                                     .payload_len = 1U};
            status = xlink_runtime_send(runtime, &msg);
        }
    }
    xlink_status_t stopped = xlink_runtime_destroy(runtime);
    return status == XLINK_OK && stopped == XLINK_OK && first.delivered &&
                   second.delivered
               ? 0
               : 1;
}
