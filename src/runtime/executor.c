/**
 * \file            executor.c
 * \brief           Bounded non-preemptive selection on the system owner
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "system_internal.h"

typedef struct {
    const xlink_exec_budget_t* budget;
    xlink_exec_budget_t protected_used;
    xlink_exec_result_t* result;
} meter_t;

typedef struct {
    uint64_t deadline_us;
    uint16_t task;
} selection_t;

static bool in_protected_class(const xlink_exec_task_t* task) {
    return task->service <= XLINK_EXEC_REALTIME;
}

static bool fit(uint32_t available, uint32_t cost, uint32_t withheld,
                uint32_t protected_used) {
    const uint32_t held =
        withheld > protected_used ? withheld - protected_used : 0;
    return held <= available && cost <= available - held;
}

static uint8_t limits(const xlink_deployment_t* deployment,
                      const meter_t* meter, const xlink_exec_task_t* task) {
    const xlink_exec_budget_t* budget = meter->budget;
    const xlink_exec_result_t* result = meter->result;
    const uint32_t cpu = budget->max_cpu_us - result->charged_us;
    const uint32_t work = budget->max_work_items - result->work_items;
    const uint16_t rx = (uint16_t)(budget->max_rx_records - result->rx_records);
    const uint16_t tx = (uint16_t)(budget->max_tx_records - result->tx_records);
    const uint32_t cost = deployment->scan_us + task->wcet_us;
    const bool receive = (task->flags & XLINK_EXEC_RX) != 0;
    const bool send = (task->flags & XLINK_EXEC_TX) != 0;
    uint8_t reasons = 0;
    if (!work) {
        reasons |= XLINK_EXEC_LIMIT_WORK;
    }
    if (cpu < cost) {
        reasons |= XLINK_EXEC_LIMIT_CPU;
    }
    if (receive && !rx) {
        reasons |= XLINK_EXEC_LIMIT_RX;
    }
    if (send && !tx) {
        reasons |= XLINK_EXEC_LIMIT_TX;
    }
    if (!reasons && !in_protected_class(task)) {
        const xlink_exec_budget_t* reserve = &deployment->reserve;
        const xlink_exec_budget_t* high = &meter->protected_used;
        if (!fit(cpu, cost, reserve->max_cpu_us, high->max_cpu_us) ||
            !fit(work, 1, reserve->max_work_items, high->max_work_items) ||
            (receive &&
             !fit(rx, 1, reserve->max_rx_records, high->max_rx_records)) ||
            (send &&
             !fit(tx, 1, reserve->max_tx_records, high->max_tx_records))) {
            reasons |= XLINK_EXEC_LIMIT_RESERVE;
        }
    }
    return reasons;
}

static bool work_window(const xlink_exec_task_t* task,
                        const xlink_exec_slot_t* slot, uint64_t now_us,
                        xlink_exec_window_t* window) {
    *window = (xlink_exec_window_t){now_us, UINT64_MAX};
    const bool timed =
        task->ready && task->ready(task->context, now_us, window);
    if (!timed && !slot->pending) {
        return false;
    }
    if (slot->pending && (!timed || window->ready_us > now_us)) {
        *window = (xlink_exec_window_t){now_us, UINT64_MAX};
    }
    if (task->period_us && !slot->tokens) {
        if (UINT64_MAX - slot->refill_us < task->period_us) {
            return false;
        }
        const uint64_t credit_us = slot->refill_us + task->period_us;
        if (window->ready_us < credit_us) {
            window->ready_us = credit_us;
        }
    }
    return true;
}

static uint16_t round_robin_rank(uint16_t index, uint16_t cursor,
                                 uint16_t count) {
    return index >= cursor ? (uint16_t)(index - cursor)
                           : (uint16_t)(count - cursor + index);
}

static bool earlier(const xlink_system_t* system, const selection_t* best,
                    uint16_t index, uint64_t deadline_us) {
    const xlink_deployment_t* deployment = system->deployment;
    const xlink_exec_task_t* tasks = deployment->tasks;
    if (best->task == XLINK_EXEC_UNATTACHED) {
        return true;
    }
    const uint8_t service = tasks[index].service;
    if (service != tasks[best->task].service) {
        return service < tasks[best->task].service;
    }
    if (service == XLINK_EXEC_REALTIME) {
        return deadline_us < best->deadline_us;
    }
    if (service == XLINK_EXEC_TRANSACTIONAL ||
        service == XLINK_EXEC_BACKGROUND) {
        const uint16_t cursor = service == XLINK_EXEC_TRANSACTIONAL
                                    ? system->transaction_cursor
                                    : system->background_cursor;
        return round_robin_rank(index, cursor, deployment->task_count) <
               round_robin_rank(best->task, cursor, deployment->task_count);
    }
    return false;
}

static void offer_wakeup(xlink_exec_result_t* result, uint64_t wake_us) {
    if (!result->has_next || wake_us < result->next_us) {
        result->has_next = true;
        result->next_us = wake_us;
    }
}

static selection_t select_work(xlink_system_t* system, meter_t* meter,
                               uint64_t now_us) {
    const xlink_deployment_t* deployment = system->deployment;
    xlink_exec_result_t* result = meter->result;
    selection_t selected = {.task = XLINK_EXEC_UNATTACHED};
    result->has_next = false;
    result->next_us = 0;
    const bool observation = !meter->budget->max_work_items;
    /* An exhausted but reusable poll must wake again. A lane that cannot fit
     * even a fresh budget should wait for a budget change or external event. */
    xlink_exec_result_t unused = {0};
    const meter_t fresh = {.budget = meter->budget, .result = &unused};
    for (uint16_t index = 0; index < deployment->task_count; ++index) {
        const xlink_exec_task_t* task = &deployment->tasks[index];
        const xlink_exec_slot_t* slot = &system->slots[index];
        xlink_exec_window_t window;
        if (!xlink_system_task_live(system, task) ||
            !work_window(task, slot, now_us, &window)) {
            continue;
        }
        const uint64_t wake =
            window.ready_us > now_us ? window.ready_us : now_us;
        if (wake > now_us) {
            if (observation || !limits(deployment, &fresh, task)) {
                offer_wakeup(result, wake);
            }
            continue;
        }
        const uint8_t reasons = limits(deployment, meter, task);
        result->limits |= reasons;
        if (observation || !reasons || !limits(deployment, &fresh, task)) {
            offer_wakeup(result, wake);
        }
        if (!reasons && earlier(system, &selected, index, window.deadline_us)) {
            selected = (selection_t){window.deadline_us, index};
        }
    }
    return selected;
}

static bool cpu_time(xlink_system_t* system, uint64_t* at_us) {
    const xlink_deployment_t* deployment = system->deployment;
    *at_us = deployment->cpu_now ? deployment->cpu_now(deployment->cpu_context)
                                 : deployment->now(deployment->clock_context);
    if (*at_us < system->last_cpu) {
        return false;
    }
    system->last_cpu = *at_us;
    return true;
}

static bool current_time(xlink_system_t* system, uint64_t* now_us) {
    const xlink_deployment_t* deployment = system->deployment;
    *now_us = deployment->now(deployment->clock_context);
    if (*now_us < system->last_now) {
        return false;
    }
    system->last_now = *now_us;
    return true;
}

static void spend_token(const xlink_exec_task_t* task, xlink_exec_slot_t* slot,
                        uint64_t now_us) {
    if (!task->period_us) {
        return;
    }
    if (slot->tokens < task->burst) {
        const uint64_t refill = (now_us - slot->refill_us) / task->period_us;
        const uint16_t missing = (uint16_t)(task->burst - slot->tokens);
        if (refill >= missing) {
            slot->tokens = task->burst;
        } else {
            slot->tokens = (uint16_t)(slot->tokens + (uint16_t)refill);
            slot->refill_us += refill * task->period_us;
        }
    }
    if (slot->tokens == task->burst) {
        slot->refill_us = now_us;
    }
    --slot->tokens;
}

static void account_dispatch(xlink_system_t* system, meter_t* meter,
                             uint16_t index, uint64_t now_us) {
    const xlink_deployment_t* deployment = system->deployment;
    const xlink_exec_task_t* task = &deployment->tasks[index];
    xlink_exec_slot_t* slot = &system->slots[index];
    xlink_exec_result_t* result = meter->result;
    slot->pending = false;
    spend_token(task, slot, now_us);
    const uint16_t following =
        index + 1U < deployment->task_count ? (uint16_t)(index + 1U) : 0;
    if (task->service == XLINK_EXEC_TRANSACTIONAL) {
        system->transaction_cursor = following;
    } else if (task->service == XLINK_EXEC_BACKGROUND) {
        system->background_cursor = following;
    }
    ++result->work_items;
    result->charged_us += task->wcet_us;
    const uint16_t rx = (task->flags & XLINK_EXEC_RX) != 0;
    const uint16_t tx = (task->flags & XLINK_EXEC_TX) != 0;
    result->rx_records = (uint16_t)(result->rx_records + rx);
    result->tx_records = (uint16_t)(result->tx_records + tx);
    if (in_protected_class(task)) {
        xlink_exec_budget_t* high = &meter->protected_used;
        ++high->max_work_items;
        high->max_cpu_us += deployment->scan_us + task->wcet_us;
        high->max_rx_records = (uint16_t)(high->max_rx_records + rx);
        high->max_tx_records = (uint16_t)(high->max_tx_records + tx);
    }
}

static xlink_status_t observe_cost(xlink_system_t* system, uint64_t started_us,
                                   uint64_t before_us, uint32_t declared_us,
                                   xlink_exec_result_t* result, uint16_t task) {
    uint64_t after_us;
    if (cpu_time(system, &after_us)) {
        result->cpu_us = after_us - started_us;
        if (after_us - before_us <= declared_us) {
            return XLINK_OK;
        }
        result->limits |= XLINK_EXEC_OVERRUN;
        result->error_task = task;
        system->faulted = true;
        return XLINK_TIMEOUT;
    }
    result->error_task = task;
    system->faulted = true;
    return XLINK_INVALID;
}

xlink_status_t xlink_system_poll(xlink_system_t* system,
                                 const xlink_exec_budget_t* budget,
                                 xlink_exec_result_t* result) {
    if (!system || !budget || !result || !system->deployment) {
        return XLINK_INVALID;
    }
    if (system->calling) {
        return XLINK_BUSY;
    }
    if (system->phase < XLINK_SYSTEM_RUNNING ||
        system->phase >= XLINK_SYSTEM_RELEASING ||
        (system->phase == XLINK_SYSTEM_RUNNING && system->faulted)) {
        return XLINK_DENIED;
    }
    system->calling = true;
    *result = (xlink_exec_result_t){.error_task = XLINK_EXEC_UNATTACHED};
    const xlink_deployment_t* deployment = system->deployment;
    const uint32_t scan_us = deployment->scan_us;
    xlink_status_t status = XLINK_OK;
    meter_t meter = {.budget = budget, .result = result};
    uint64_t started_us = 0;
    if (budget->max_cpu_us >= scan_us && !cpu_time(system, &started_us)) {
        system->faulted = true;
        status = XLINK_INVALID;
    }
    while (status == XLINK_OK) {
        if (budget->max_cpu_us - result->charged_us < scan_us) {
            result->limits |= XLINK_EXEC_LIMIT_CPU;
            break;
        }
        const uint64_t before_scan = system->last_cpu;
        uint64_t now_us;
        if (!current_time(system, &now_us)) {
            system->faulted = true;
            status = XLINK_INVALID;
            break;
        }
        const selection_t selected = select_work(system, &meter, now_us);
        result->charged_us += scan_us;
        status = observe_cost(system, started_us, before_scan, scan_us, result,
                              XLINK_EXEC_UNATTACHED);
        if (status != XLINK_OK || selected.task == XLINK_EXEC_UNATTACHED) {
            break;
        }
        const uint64_t before_dispatch = system->last_cpu;
        const xlink_exec_task_t* task = &deployment->tasks[selected.task];
        uint64_t dispatch_us;
        if (!current_time(system, &dispatch_us)) {
            system->faulted = true;
            status = XLINK_INVALID;
            break;
        }
        account_dispatch(system, &meter, selected.task, dispatch_us);
        const xlink_status_t outcome = task->run(task->context, dispatch_us);
        status = observe_cost(system, started_us, before_dispatch,
                              task->wcet_us, result, selected.task);
        if (status == XLINK_OK && outcome != XLINK_OK &&
            outcome != XLINK_BUSY && outcome != XLINK_NOT_FOUND) {
            result->error_task = selected.task;
            status = outcome;
        }
    }
    if (system->faulted && status != XLINK_OK) {
        result->has_next = false;
    }
    system->calling = false;
    return status;
}
