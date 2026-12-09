/**
 * \file            wake.c
 * \brief           Owner wake on a dedicated FreeRTOS notification
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/freertos/wake.h>

#include "FreeRTOS.h"
#include "task.h"

void xlink_freertos_notify(void* owner_task) {
    if (owner_task) {
        (void)xTaskNotifyGive((TaskHandle_t)owner_task);
    }
}

void xlink_freertos_notify_from_isr(void* owner_task) {
    if (owner_task) {
        BaseType_t yield = pdFALSE;
        vTaskNotifyGiveFromISR((TaskHandle_t)owner_task, &yield);
        portYIELD_FROM_ISR(yield);
    }
}

xlink_status_t xlink_freertos_wait(uint32_t ticks) {
    TickType_t delay = (TickType_t)ticks;
    if ((uint32_t)delay != ticks || delay == portMAX_DELAY) {
        return XLINK_INVALID;
    }
    return ulTaskNotifyTake(pdTRUE, delay) != 0U ? XLINK_OK : XLINK_TIMEOUT;
}
