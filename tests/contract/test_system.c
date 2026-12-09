/**
 * \file            test_system.c
 * \brief           Verify owner scheduling, fences and activation isolation
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/runtime/system.h>

#define CHECK(expression)                                                      \
    do {                                                                       \
        if (!(expression)) {                                                   \
            fprintf(stderr, "%d: %s\n", __LINE__, #expression);                \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_system_t system;
    uint64_t now;
    uint64_t cpu;
    uint64_t generation;
    uint8_t history[48];
    size_t size;
    xlink_status_t recursion;
    bool borrow;
    bool fail_start;
} fixture_t;

typedef struct {
    fixture_t* fixture;
    uint8_t id;
} stage_t;

typedef struct {
    fixture_t* fixture;
    uint64_t ready_us;
    uint64_t deadline_us;
    uint64_t dispatch_us;
    uint32_t observed_us;
    uint32_t observe_us;
    uint32_t advance_us;
    unsigned pending;
    uint8_t id;
    bool returns_busy;
} work_t;

static uint64_t now(void* context) {
    return ((const fixture_t*)context)->now;
}

static uint64_t cpu(void* context) {
    return ((const fixture_t*)context)->cpu;
}

static void log_id(fixture_t* f, uint8_t id) {
    if (f->size < sizeof(f->history)) {
        f->history[f->size++] = id;
    }
}

static xlink_status_t enable(void* context, uint64_t generation) {
    stage_t* s = context;
    fixture_t* f = s->fixture;
    log_id(f, s->id);
    f->generation = generation;
    f->recursion = xlink_system_stop(&f->system);
    if (!s->id) {
        f->borrow = true;
    }
    return f->fail_start && s->id ? XLINK_IO : XLINK_OK;
}

static xlink_status_t quiesce(void* context) {
    stage_t* s = context;
    log_id(s->fixture, (uint8_t)(10U + s->id));
    return XLINK_OK;
}

static xlink_status_t drain(void* context) {
    stage_t* s = context;
    log_id(s->fixture, (uint8_t)(20U + s->id));
    return XLINK_OK;
}

static xlink_status_t fence(void* context) {
    stage_t* s = context;
    if (!s->id && s->fixture->borrow) {
        return XLINK_BUSY;
    }
    log_id(s->fixture, (uint8_t)(30U + s->id));
    return XLINK_OK;
}

static xlink_status_t release(void* context) {
    stage_t* s = context;
    if (s->fixture->borrow) {
        return XLINK_IO;
    }
    log_id(s->fixture, (uint8_t)(40U + s->id));
    return XLINK_OK;
}

static xlink_status_t complete(void* context, uint64_t now_us) {
    fixture_t* f = context;
    (void)now_us;
    log_id(f, 50);
    if (!f->borrow) {
        return XLINK_DUPLICATE;
    }
    f->borrow = false;
    return XLINK_OK;
}

static bool ready(void* context, uint64_t now_us, xlink_exec_window_t* window) {
    work_t* work = context;
    (void)now_us;
    work->fixture->cpu += work->observe_us;
    work->fixture->now += work->advance_us;
    *window = (xlink_exec_window_t){work->ready_us, work->deadline_us};
    return work->pending != 0;
}

static xlink_status_t run(void* context, uint64_t now_us) {
    work_t* work = context;
    fixture_t* f = work->fixture;
    log_id(f, work->id);
    work->dispatch_us = now_us;
    f->cpu += work->observed_us;
    --work->pending;
    return work->returns_busy ? XLINK_BUSY : XLINK_OK;
}

static xlink_deployment_t
deployment(fixture_t* f, const xlink_exec_task_t* tasks, uint16_t task_count) {
    return (xlink_deployment_t){.tasks = tasks,
                                .now = now,
                                .clock_context = f,
                                .cpu_now = cpu,
                                .cpu_context = f,
                                .generation = 4,
                                .scan_us = 2,
                                .task_count = task_count};
}

static xlink_exec_task_t task(work_t* work, uint8_t service, uint8_t flags) {
    return (xlink_exec_task_t){
        .ready = ready,
        .run = run,
        .context = work,
        .wcet_us = 3,
        .period_us = service == XLINK_EXEC_BACKGROUND ? 100U : 0U,
        .burst = service == XLINK_EXEC_BACKGROUND ? 8 : 0,
        .stage = XLINK_EXEC_UNATTACHED,
        .service = service,
        .flags = flags};
}

static int rollback_and_fence(bool fail_start) {
    fixture_t f = {.fail_start = fail_start};
    stage_t sides[] = {{&f, 0}, {&f, 1}};
    const xlink_system_stage_ops_t ops = {enable, quiesce, drain, fence,
                                          release};
    const xlink_system_stage_t stages[] = {{&ops, &sides[0]},
                                           {&ops, &sides[1]}};
    const xlink_exec_task_t tasks[] = {{.run = complete,
                                        .context = &f,
                                        .wcet_us = 1,
                                        .stage = 0,
                                        .service = XLINK_EXEC_CRITICAL,
                                        .flags = XLINK_EXEC_DRAIN},
                                       {.run = complete,
                                        .context = &f,
                                        .wcet_us = 1,
                                        .stage = 1,
                                        .service = XLINK_EXEC_CRITICAL,
                                        .flags = XLINK_EXEC_DRAIN}};
    xlink_deployment_t d = deployment(&f, tasks, 2);
    d.stages = stages;
    d.stage_count = 2;
    xlink_exec_slot_t slots[2];
    xlink_workspace_t workspace = {.tasks = slots, .task_capacity = 1};
    CHECK(xlink_system_state(&f.system) == XLINK_SYSTEM_EMPTY);
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_NO_SPACE);
    CHECK(xlink_system_state(&f.system) == XLINK_SYSTEM_EMPTY);
    workspace.task_capacity = 2;
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_state(&f.system) == XLINK_SYSTEM_READY);
    CHECK(xlink_system_start(&f.system) == (fail_start ? XLINK_IO : XLINK_OK));
    CHECK(f.generation == 4 && f.recursion == XLINK_BUSY);
    CHECK(xlink_system_stop(&f.system) == XLINK_BUSY);
    CHECK(xlink_system_state(&f.system) == XLINK_SYSTEM_FENCING);
    CHECK(xlink_system_wake(&f.system, 0, 3) == XLINK_NOT_FOUND);
    CHECK(xlink_system_wake(&f.system, 1, 4) == XLINK_DENIED);
    CHECK(xlink_system_stop(&f.system) == XLINK_BUSY);
    CHECK(f.size == 7 && f.borrow);
    CHECK(xlink_system_wake(&f.system, 0, 4) == XLINK_OK);
    CHECK(xlink_system_wake(&f.system, 0, 4) == XLINK_OK);
    const xlink_exec_budget_t budget = {2, 10, 0, 0};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(result.work_items == 1 && f.size == 8 && !f.borrow);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    CHECK(xlink_system_state(&f.system) == XLINK_SYSTEM_STOPPED);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    const uint8_t order[] = {0, 1, 11, 10, 21, 20, 31, 50, 30, 41, 40};
    CHECK(f.size == sizeof(order));
    CHECK(!memcmp(f.history, order, sizeof(order)));
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_DENIED);
    d.generation = 5;
    f.fail_start = false;
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    CHECK(xlink_system_wake(&f.system, 0, 4) == XLINK_NOT_FOUND);
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(!result.work_items && !result.has_next && f.borrow);
    CHECK(xlink_system_stop(&f.system) == XLINK_BUSY);
    CHECK(xlink_system_wake(&f.system, 0, 5) == XLINK_OK);
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

static int service_order(void) {
    fixture_t f = {0};
    work_t work[] = {{.fixture = &f, .id = 1, .pending = 2},
                     {.fixture = &f, .id = 2, .pending = 2},
                     {.fixture = &f, .id = 3, .pending = 2},
                     {.fixture = &f, .id = 4, .pending = 2},
                     {.fixture = &f, .id = 5, .pending = 1, .deadline_us = 20},
                     {.fixture = &f, .id = 6, .pending = 1, .deadline_us = 10},
                     {.fixture = &f, .id = 7, .pending = 1}};
    const xlink_exec_task_t tasks[] = {
        task(&work[0], XLINK_EXEC_BACKGROUND, XLINK_EXEC_TX),
        task(&work[1], XLINK_EXEC_BACKGROUND, 0),
        task(&work[2], XLINK_EXEC_TRANSACTIONAL, XLINK_EXEC_RX),
        task(&work[3], XLINK_EXEC_TRANSACTIONAL, 0),
        task(&work[4], XLINK_EXEC_REALTIME, 0),
        task(&work[5], XLINK_EXEC_REALTIME, 0),
        task(&work[6], XLINK_EXEC_CRITICAL, XLINK_EXEC_RX | XLINK_EXEC_TX)};
    xlink_exec_slot_t slots[7];
    xlink_workspace_t workspace = {slots, 7};
    const xlink_deployment_t d = deployment(&f, tasks, 7);
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    const xlink_exec_budget_t budget = {12, 100, 12, 12};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    const uint8_t order[] = {7, 6, 5, 3, 4, 3, 4, 1, 2, 1, 2};
    CHECK(f.size == sizeof(order));
    CHECK(!memcmp(f.history, order, sizeof(order)));
    CHECK(result.rx_records == 3 && result.tx_records == 3);
    CHECK(result.work_items == sizeof(order) && result.charged_us == 57);
    CHECK(!result.has_next && !result.cpu_us && !result.limits);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

static int protected_credit(void) {
    fixture_t f = {0};
    work_t low = {.fixture = &f, .id = 1, .pending = 8, .returns_busy = true};
    work_t high = {.fixture = &f, .id = 2, .pending = 1, .ready_us = 1};
    const xlink_exec_task_t tasks[] = {
        task(&low, XLINK_EXEC_BACKGROUND, XLINK_EXEC_RX | XLINK_EXEC_TX),
        task(&high, XLINK_EXEC_REALTIME, XLINK_EXEC_RX)};
    xlink_exec_slot_t slots[2];
    xlink_workspace_t workspace = {slots, 2};
    xlink_deployment_t d = deployment(&f, tasks, 2);
    d.reserve = (xlink_exec_budget_t){2, 15, 2, 0};
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    const xlink_exec_budget_t budget = {4, 40, 3, 4};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(f.size == 1 && f.history[0] == 1 && low.pending == 7);
    CHECK(result.work_items == 1 && result.rx_records == 1 &&
          result.tx_records == 1);
    CHECK(result.limits & XLINK_EXEC_LIMIT_RESERVE);
    f.now = 1;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(f.size == 3 && f.history[1] == 2 && f.history[2] == 1);
    CHECK(result.work_items == 2 && result.rx_records == 2 &&
          result.tx_records == 1);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

static int time_and_refill(void) {
    fixture_t f = {.now = 4999};
    work_t work = {
        .fixture = &f, .pending = 6, .observed_us = 1, .observe_us = 1};
    xlink_exec_task_t t = task(&work, XLINK_EXEC_BACKGROUND, XLINK_EXEC_TX);
    t.burst = 1;
    xlink_exec_slot_t slot;
    xlink_workspace_t workspace = {&slot, 1};
    const xlink_deployment_t d = deployment(&f, &t, 1);
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    xlink_exec_budget_t budget = {1, 4, 0, 1};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(result.work_items == 0 && (result.limits & XLINK_EXEC_LIMIT_CPU));
    CHECK(result.cpu_us == 1 && result.charged_us == 2 && work.pending == 6);
    budget.max_cpu_us = 7;
    budget.max_work_items = 2;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(result.work_items == 1 && result.cpu_us == 3 &&
          result.charged_us == 7);
    CHECK(result.has_next && result.next_us == 5099 && work.pending == 5);
    f.now = 5000;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(!result.work_items && result.next_us == 5099);
    f.now = 5099;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(result.work_items == 1 && result.next_us == 5199);
    f.now = 5199;
    work.observed_us = 4;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_TIMEOUT);
    CHECK(result.work_items == 1 && result.error_task == 0 &&
          (result.limits & XLINK_EXEC_OVERRUN));
    CHECK(xlink_system_state(&f.system) == XLINK_SYSTEM_FAULTED);
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_DENIED);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

static int observation_and_clock_faults(void) {
    fixture_t f = {.now = 2};
    work_t work = {.fixture = &f, .pending = 1, .ready_us = 4};
    xlink_exec_task_t t = task(&work, XLINK_EXEC_CRITICAL, 0);
    xlink_exec_slot_t slot;
    xlink_workspace_t workspace = {&slot, 1};
    xlink_deployment_t d = deployment(&f, &t, 1);
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    xlink_exec_budget_t budget = {0, 10, 0, 0};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(!result.work_items && result.has_next && result.next_us == 4);
    work.observe_us = 3;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_TIMEOUT);
    CHECK(!result.work_items && result.error_task == XLINK_EXEC_UNATTACHED);
    CHECK(result.limits & XLINK_EXEC_OVERRUN);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    ++d.generation;
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    work.observe_us = 0;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    --f.now;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_INVALID);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

static int dispatch_anchor_and_limit(void) {
    fixture_t f = {.now = 1};
    work_t work = {.fixture = &f, .pending = 1, .advance_us = 3};
    xlink_exec_task_t t = task(&work, XLINK_EXEC_CRITICAL, XLINK_EXEC_TX);
    xlink_exec_slot_t slot = {.tokens = 99};
    xlink_workspace_t workspace = {&slot, 1};
    xlink_deployment_t d = deployment(&f, &t, 1);
    t.burst = 1;
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_INVALID);
    CHECK(slot.tokens == 99 &&
          xlink_system_state(&f.system) == XLINK_SYSTEM_EMPTY);
    t.burst = 0;
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    xlink_exec_budget_t budget = {3, 20, 0, 0};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(!result.has_next && !result.work_items &&
          result.limits == XLINK_EXEC_LIMIT_TX);
    CHECK(f.now == 4 && work.pending == 1);
    budget.max_tx_records = 1;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(result.work_items == 1 && result.tx_records == 1 &&
          work.dispatch_us == 7);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    ++d.generation;
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

static int clock_ceiling(void) {
    fixture_t f = {.now = UINT64_MAX - 1U};
    work_t work = {.fixture = &f, .pending = 4};
    xlink_exec_task_t t = task(&work, XLINK_EXEC_BACKGROUND, 0);
    t.burst = 1;
    xlink_exec_slot_t slot;
    xlink_workspace_t workspace = {&slot, 1};
    const xlink_deployment_t d = deployment(&f, &t, 1);
    CHECK(xlink_system_init(&f.system, &d, &workspace) == XLINK_OK);
    CHECK(xlink_system_start(&f.system) == XLINK_OK);
    const xlink_exec_budget_t budget = {4, 20, 0, 0};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(result.work_items == 1 && slot.tokens == 0 && !result.has_next);
    f.now = UINT64_MAX;
    CHECK(xlink_system_poll(&f.system, &budget, &result) == XLINK_OK);
    CHECK(!result.work_items && !result.has_next && !slot.tokens);
    CHECK(xlink_system_stop(&f.system) == XLINK_OK);
    return 0;
}

int main(void) {
    return rollback_and_fence(false) || rollback_and_fence(true) ||
           service_order() || protected_credit() || time_and_refill() ||
           observation_and_clock_faults() || dispatch_anchor_and_limit() ||
           clock_ceiling();
}
