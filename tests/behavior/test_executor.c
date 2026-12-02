/**
 * \file            test_executor.c
 * \brief           Exercise a single owner under a one-operation work budget
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <xlink/executor.h>

#define REQUIRE(x)                                                             \
    do {                                                                       \
        if (!(x)) {                                                            \
            fprintf(stderr, "%s:%d %s\n", __FILE__, __LINE__, #x);             \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static xlink_status_t receive(void* context, const xlink_msg_t* message,
                              uint32_t now_ms) {
    (void)now_ms;
    if (message->payload_len != 1 || message->payload[0] != 42) {
        return XLINK_INVALID;
    }
    ++*(unsigned*)context;
    return XLINK_OK;
}

int main(void) {
    unsigned delivered = 0;
    xlink_node_config_t nodes[] = {
        {.id = 1, .session = 1, .receive = receive, .context = &delivered},
        {.id = 2, .session = 1, .receive = receive, .context = &delivered},
    };
    const xlink_queue_class_t queues[] = {{.packet_size = 48, .count = 2}};
    xlink_runtime_config_t cfg = {.nodes = nodes,
                                  .node_count = 2,
                                  .queues = queues,
                                  .queue_class_count = 1};
    size_t size = 0, alignment = 0, used = 0;
    REQUIRE(xlink_runtime_requirements(&cfg, &size, &alignment) == XLINK_OK);
    void* memory = malloc(size);
    REQUIRE(memory != NULL);
    xlink_runtime_t* rt = NULL;
    REQUIRE(xlink_runtime_init(&cfg, memory, size, &rt) == XLINK_OK);
    xlink_executor_t owner;
    REQUIRE(xlink_executor_init(&owner, rt, NULL, 0) == XLINK_OK);
    const uint8_t value = 42;
    const xlink_msg_t msg = {.type = XLINK_DATA,
                             .source = 1,
                             .destination = 2,
                             .session = 1,
                             .port = 3,
                             .hops = 4,
                             .payload = &value,
                             .payload_len = 1};
    REQUIRE(xlink_runtime_send(rt, &msg) == XLINK_OK);
    REQUIRE(delivered == 0);
    uint32_t delay = 999;
    REQUIRE(xlink_executor_deadline(&owner, 10, &delay) && delay == 0);
    REQUIRE(xlink_executor_step(&owner, 10, 0, &used) == XLINK_OK &&
            used == 0 && delivered == 0);
    REQUIRE(xlink_executor_step(&owner, 10, 1, &used) == XLINK_OK &&
            used == 1 && delivered == 1);
    REQUIRE(!xlink_executor_deadline(&owner, 10, &delay));
    REQUIRE(xlink_runtime_destroy(rt) == XLINK_OK);
    free(memory);
    return 0;
}
