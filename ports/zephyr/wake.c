/**
 * \file            wake.c
 * \brief           Coalescing owner wake across Zephyr IRQ and thread context
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/zephyr/wake.h>

#include <zephyr/kernel.h>

void xlink_zephyr_notify(void* semaphore) {
    if (semaphore) {
        k_sem_give(semaphore);
    }
}

xlink_status_t xlink_zephyr_wait(void* semaphore, uint32_t timeout_ms) {
    if (!semaphore || k_is_in_isr()) {
        return XLINK_INVALID;
    }
    uint64_t ticks = k_ms_to_ticks_ceil64(timeout_ms);
    if (ticks > INT64_MAX || (uint64_t)(k_ticks_t)ticks != ticks ||
        (k_ticks_t)ticks == K_TICKS_FOREVER) {
        return XLINK_INVALID;
    }
    return k_sem_take(semaphore, K_TICKS((k_ticks_t)ticks)) == 0
               ? XLINK_OK
               : XLINK_TIMEOUT;
}
