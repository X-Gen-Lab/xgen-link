/**
 * \file            executor.c
 * \brief           Fair single-owner work and wakeup selection
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/executor.h>

xlink_status_t xlink_executor_init(xlink_executor_t* executor,
                                   xlink_runtime_t* runtime,
                                   xlink_messenger_t* const* endpoints,
                                   size_t count) {
    if (executor == NULL || runtime == NULL || count == SIZE_MAX ||
        (count != 0 && endpoints == NULL)) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < count; ++i) {
        if (endpoints[i] == NULL) {
            return XLINK_INVALID;
        }
    }
    *executor = (xlink_executor_t){
        .runtime = runtime, .endpoints = endpoints, .count = count};
    return XLINK_OK;
}

xlink_status_t xlink_executor_step(xlink_executor_t* executor, uint32_t now_ms,
                                   size_t budget, size_t* used) {
    if (executor == NULL || executor->runtime == NULL || used == NULL) {
        return XLINK_INVALID;
    }
    if (executor->active) {
        return XLINK_BUSY;
    }
    executor->active = true;
    *used = 0;
    size_t idle = 0;
    xlink_status_t result = XLINK_OK;
    while (budget != 0 && idle <= executor->count) {
        size_t attempts = 0;
        size_t slot = executor->cursor;
        executor->cursor = slot == executor->count ? 0 : slot + 1;
        xlink_status_t status =
            slot == 0
                ? xlink_runtime_poll(executor->runtime, now_ms, 1, &attempts)
                : xlink_messaging_poll(executor->endpoints[slot - 1], now_ms, 1,
                                       &attempts);
        if (result == XLINK_OK && status != XLINK_OK) {
            result = status;
        }
        idle = attempts == 0 ? idle + 1 : 0;
        *used += attempts;
        --budget;
    }
    executor->active = false;
    return result;
}

bool xlink_executor_deadline(const xlink_executor_t* executor, uint32_t now_ms,
                             uint32_t* delay_ms) {
    if (executor == NULL || executor->runtime == NULL || delay_ms == NULL) {
        return false;
    }
    uint32_t next = 0;
    bool found = xlink_runtime_deadline(executor->runtime, now_ms, &next);
    for (size_t i = 0; i < executor->count && (!found || next != 0); ++i) {
        uint32_t delay;
        if (xlink_messaging_deadline(executor->endpoints[i], now_ms, &delay) &&
            (!found || delay < next)) {
            next = delay;
            found = true;
        }
    }
    if (found) {
        *delay_ms = next;
    }
    return found;
}
