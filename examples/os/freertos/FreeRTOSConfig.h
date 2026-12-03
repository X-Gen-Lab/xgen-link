/**
 * \file            FreeRTOSConfig.h
 * \brief           Configuration for the POSIX simulator and static owner task
 * \author          X-Gen Lab
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdlib.h>

#define configUSE_PREEMPTION                1
#define configCPU_CLOCK_HZ                  1000000U
#define configTICK_RATE_HZ                  1000U
#define configTICK_TYPE_WIDTH_IN_BITS       TICK_TYPE_WIDTH_64_BITS
#define configMAX_PRIORITIES                4
#define configMINIMAL_STACK_SIZE            4096U
#define configMAX_TASK_NAME_LEN             16
#define configUSE_IDLE_HOOK                 0
#define configUSE_TICK_HOOK                 0
#define configUSE_TIMERS                    0
#define configSUPPORT_STATIC_ALLOCATION     1
#define configSUPPORT_DYNAMIC_ALLOCATION    0
#define configKERNEL_PROVIDED_STATIC_MEMORY 1
#define INCLUDE_vTaskDelay                  1
#define INCLUDE_vTaskSuspend                1
#define INCLUDE_vTaskDelete                 1
#define INCLUDE_xTaskGetCurrentTaskHandle   1

#define configASSERT(condition)                                                \
    do {                                                                       \
        if (!(condition)) {                                                    \
            abort();                                                           \
        }                                                                      \
    } while (0)

#endif /* FREERTOS_CONFIG_H */
