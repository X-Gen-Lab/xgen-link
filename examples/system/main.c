/**
 * \file            main.c
 * \brief           Run an isolated Flow through four static deployments
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <xlink/runtime/system_runtime.h>

#include "paths.h"

#define CHECK(e)                                                               \
    do {                                                                       \
        if (!(e)) {                                                            \
            fprintf(stderr, "%d: %s\n", __LINE__, #e);                         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { TARGET = 1001, TELEMETRY = 2001 };

typedef struct {
    xlink_t runtime;
    xlink_config_t config;
    xlink_kernel_config_t kernel;
    xlink_kernel_node_t nodes[2];
    xlink_kernel_flow_t flows[2];
    xlink_kernel_slot_t slots[2];
    uint32_t sequences[2];
    uint64_t gens[2];
    uint64_t deadline;
    path_t* path;
    uint64_t adopted_at;
    unsigned feedback;
    uint8_t values[2];
    uint8_t adopted;
} endpoint_t;

static void use_sample(void* context, const xlink_kernel_flow_t* flow,
                       const xlink_kernel_message_t* sample) {
    endpoint_t* e = context;
    if (flow->id == TARGET) {
        e->adopted_at = e->path->now;
        e->adopted = sample->data[0];
    } else {
        ++e->feedback;
    }
}

static void assemble(endpoint_t* e, path_t* path, bool producer) {
    const bool local = path->medium == LOCAL;
    const bool outgoing = producer && !local;
    e->path = path;
    e->nodes[0].id = (producer || local) ? 1 : 2;
    e->nodes[1].id = (producer || local) ? 2 : 1;
    e->gens[0] = 1;
    e->gens[1] = 1;
    e->flows[0] = (xlink_kernel_flow_t){.id = TARGET,
                                        .source = 1,
                                        .source_endpoint = 4,
                                        .destination = 2,
                                        .destination_endpoint = 7,
                                        .schema = 1,
                                        .size = 1,
                                        .window = 16,
                                        .kind = XLINK_KERNEL_SAMPLE,
                                        .traffic_class = XLINK_KERNEL_REALTIME,
                                        .timed = true,
                                        .receive = outgoing ? NULL : use_sample,
                                        .context = e};
    if (!outgoing) {
        e->flows[1] =
            (xlink_kernel_flow_t){.id = TELEMETRY,
                                  .source = 2,
                                  .source_endpoint = 8,
                                  .destination = 2,
                                  .destination_endpoint = 9,
                                  .schema = 1,
                                  .size = 1,
                                  .window = 16,
                                  .kind = XLINK_KERNEL_SAMPLE,
                                  .traffic_class = XLINK_KERNEL_BACKGROUND,
                                  .receive = use_sample,
                                  .context = e};
        e->slots[0] = (xlink_kernel_slot_t){
            .data = &e->values[0], .capacity = 1, .expires_us = &e->deadline};
        e->slots[1] =
            (xlink_kernel_slot_t){.data = &e->values[1], .capacity = 1};
    }
    e->kernel = (xlink_kernel_config_t){.domain = 1,
                                        .nodes = e->nodes,
                                        .node_count = 2,
                                        .peer_count = local ? 0 : 1,
                                        .flows = e->flows,
                                        .slots = e->slots,
                                        .flow_count = outgoing ? 1 : 2,
                                        .now = path_clock,
                                        .clock_context = path};
    e->config = (xlink_config_t){.kernel = &e->kernel,
                                 .node_generations = e->gens,
                                 .sample_sequences = e->sequences,
                                 .send_sample = xlink_runtime_record_send,
                                 .send_context = &path->send};
}

static int run(medium_t medium) {
    path_t path = {.medium = medium, .now = 50, .source_expiry = 84};
    endpoint_t from = {0}, to = {0};
    endpoint_t* sink = medium == LOCAL ? &from : &to;
    assemble(&from, &path, true);
    if (medium != LOCAL) {
        assemble(&to, &path, false);
    }
    path.accept = (xlink_runtime_record_rx_t){
        .runtime = &sink->runtime, .now = path_clock, .clock_context = &path};
    xlink_system_runtime_t publisher = {.runtime = &from.runtime,
                                        .config = &from.config};
    xlink_system_runtime_t subscriber = {.runtime = &to.runtime,
                                         .config = &to.config};
    xlink_system_runtime_t* adopter =
        medium == LOCAL ? &publisher : &subscriber;
    const uint16_t adopt_stage = medium == LOCAL ? 0 : 2;
    const xlink_system_stage_t local[] = {
        {&xlink_system_runtime_stage, &publisher}};
    const xlink_system_stage_t remote[] = {
        {&path_stage, &path},
        {&xlink_system_runtime_stage, &publisher},
        {&xlink_system_runtime_stage, &subscriber}};
    xlink_system_runtime_job_t motion = {.app = adopter,
                                         .service = XLINK_RUNTIME_FLOW};
    xlink_system_runtime_job_t logs = {
        .app = adopter, .service = XLINK_RUNTIME_FLOW, .index = 1};
    const xlink_exec_task_t tasks[] = {
        {.ready = xlink_system_runtime_ready,
         .run = xlink_system_runtime_run,
         .context = &motion,
         .wcet_us = 20,
         .stage = adopt_stage,
         .service = XLINK_EXEC_REALTIME},
        {.ready = xlink_system_runtime_ready,
         .run = xlink_system_runtime_run,
         .context = &logs,
         .wcet_us = 20,
         .period_us = 1,
         .burst = 1,
         .stage = adopt_stage,
         .service = XLINK_EXEC_BACKGROUND},
        {.ready = path_ready,
         .run = path_run,
         .context = &path,
         .wcet_us = 40,
         .stage = 0,
         .service = XLINK_EXEC_REALTIME,
         .flags = XLINK_EXEC_RX | XLINK_EXEC_TX},
    };
    const xlink_deployment_t deployment = {
        .stages = medium == LOCAL ? local : remote,
        .stage_count = medium == LOCAL ? 1 : 3,
        .tasks = tasks,
        .task_count = medium == LOCAL ? 2 : 3,
        .generation = 1,
        .now = path_clock,
        .clock_context = &path,
        .scan_us = 5,
        .reserve = {.max_work_items = 1, .max_cpu_us = 25}};
    xlink_exec_slot_t slots[3];
    xlink_workspace_t memory = {.tasks = slots, .task_capacity = 3};
    xlink_system_t system = {0};
    CHECK(xlink_system_init(&system, &deployment, &memory) == XLINK_OK);
    CHECK(xlink_system_start(&system) == XLINK_OK);
    CHECK(xlink_system_wake(&system, 0, 2) == XLINK_NOT_FOUND);
    uint8_t value = 23;
    CHECK(xlink_publish_until(&from.runtime, TARGET, &value, 1,
                              path.source_expiry) == XLINK_OK);
    value = 0;
    const xlink_exec_budget_t budget = {.max_work_items = 2,
                                        .max_cpu_us = 100,
                                        .max_rx_records = 1,
                                        .max_tx_records = 1};
    const uint64_t started = path.now;
    for (unsigned i = 0; i < 25; ++i, ++path.now) {
        CHECK(xlink_publish(&sink->runtime, TELEMETRY, &value, 1) == XLINK_OK);
        xlink_exec_result_t result;
        CHECK(xlink_system_poll(&system, &budget, &result) == XLINK_OK);
        CHECK(result.work_items <= 2 && result.charged_us <= 100);
    }
    CHECK(sink->adopted == 23 && sink->adopted_at < path.source_expiry &&
          sink->feedback);
    CHECK(xlink_system_stop(&system) == XLINK_OK);
    CHECK(xlink_system_state(&system) == XLINK_SYSTEM_STOPPED &&
          !from.runtime.config);
    const char* const names[] = {"local", "can", "uart", "udp"};
    printf("%s flow=%u value=%u virtual_age_us=%u\n", names[medium], TARGET,
           (unsigned)sink->adopted, (unsigned)(sink->adopted_at - started));
    return 0;
}

int main(void) {
    return run(LOCAL) || run(CAN) || run(UART) || run(UDP);
}
