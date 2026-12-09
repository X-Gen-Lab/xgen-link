/**
 * \file            executor_linux.c
 * \brief           Consume the installed Linux owner waiter
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/executor.h>

int main(void) {
    static xlink_linux_executor_t executor;
    xlink_linux_watch_t slot;
    xlink_linux_ready_t ready;
    xlink_linux_wait_t result;
    return xlink_linux_executor_init(&executor, &slot, 1) == XLINK_OK &&
                   xlink_linux_executor_wait(&executor, 0, &ready, 1,
                                             &result) == XLINK_OK &&
                   result.deadline && !result.count &&
                   xlink_linux_executor_deinit(&executor) == XLINK_OK
               ? 0
               : 1;
}
