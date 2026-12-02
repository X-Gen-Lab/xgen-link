/**
 * \file            main.c
 * \brief           Zephyr owner thread, timer ISR and bounded event mailbox
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../owner.h"
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#if defined(CONFIG_BOARD_NATIVE_SIM)
#include "posix_board_if.h"
#endif

K_MSGQ_DEFINE(s_events, sizeof(uint8_t), 2, 1);
static owner_storage_t s_protocol;
static uint8_t s_posted;

static void notify(struct k_timer* timer) {
    uint8_t event = (uint8_t)(s_posted + 1U);
    if (k_msgq_put(&s_events, &event, K_NO_WAIT) == 0) {
        s_posted = event;
        if (s_posted == 2U) {
            k_timer_stop(timer);
        }
    }
}

K_TIMER_DEFINE(s_source, notify, NULL);

static uint8_t next_event(void* context, uint32_t delay_ms) {
    (void)context;
    uint8_t value = 0;
    (void)k_msgq_get(&s_events, &value, K_MSEC(delay_ms));
    return value;
}

int main(void) {
    k_timer_start(&s_source, K_MSEC(3), K_MSEC(3));
    int result = owner_run(&s_protocol, k_uptime_get_32, next_event, NULL);
    k_timer_stop(&s_source);
    printk(result == 0 ? "Zephyr two-node owner PASS\n"
                       : "Zephyr owner FAIL\n");
#if defined(CONFIG_BOARD_NATIVE_SIM)
    posix_exit(result);
#endif
    return result;
}
