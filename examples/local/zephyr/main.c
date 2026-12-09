/**
 * \file            main.c
 * \brief           Zephyr owner thread, timer ISR and bounded event mailbox
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../../robot/rtos.h"
#include "../owner.h"
#include <xlink/ports/zephyr/wake.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#if defined(CONFIG_BOARD_NATIVE_SIM)
#include "posix_board_if.h"
#endif

K_MSGQ_DEFINE(s_events, sizeof(robot_rtos_event_t), 2, 1);
K_SEM_DEFINE(s_wake, 0, 1);
static uint8_t s_posted;

static void notify(struct k_timer* timer) {
    if (k_msgq_put(&s_events, robot_rtos_inputs[s_posted], K_NO_WAIT) == 0) {
        if (s_posted == 0U) {
            xlink_zephyr_notify(&s_wake);
        }
        ++s_posted;
        if (s_posted == ROBOT_RTOS_INPUTS) {
            k_timer_stop(timer);
        }
    }
}

K_TIMER_DEFINE(s_source, notify, NULL);

static uint8_t next_event(void* context, uint32_t delay_ms) {
    (void)context;
    robot_rtos_event_t value = {0};
    (void)k_msgq_get(&s_events, value, K_MSEC(delay_ms));
    return value[0];
}

int main(void) {
    k_timer_start(&s_source, K_MSEC(3), K_MSEC(3));
    int result = 1;
    if (xlink_zephyr_wait(&s_wake, 1000U) == XLINK_OK &&
        xlink_zephyr_wait(&s_wake, 0U) == XLINK_TIMEOUT) {
        result = owner_run(next_event, NULL);
    }
#ifdef XLINK_DEMO_ROBOT
    robot_rtos_event_t sample;
    if (result == 0 && (k_msgq_get(&s_events, sample, K_MSEC(1000)) != 0 ||
                        !robot_rtos_controller(sample))) {
        result = 1;
    }
#endif
    k_timer_stop(&s_source);
    printk(result == 0 ? "Zephyr two-node owner PASS\n"
                       : "Zephyr owner FAIL\n");
#ifdef XLINK_DEMO_ROBOT
    if (result == 0) {
        printk("Zephyr reference controller PASS\n");
    }
#endif
#if defined(CONFIG_BOARD_NATIVE_SIM)
    posix_exit(result);
#endif
    return result;
}
