/**
 * \file            main.c
 * \brief           FreeRTOS owner task and queue-driven independent producer
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../../robot/rtos.h"
#include "../owner.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <xlink/ports/freertos/wake.h>

typedef struct {
    QueueHandle_t events;
    TaskHandle_t owner;
    atomic_int result;
} board_t;

static board_t s_board;
static StaticTask_t s_owner_task, s_producer_task;
static StackType_t s_owner_stack[configMINIMAL_STACK_SIZE];
static StackType_t s_producer_stack[configMINIMAL_STACK_SIZE];
static StaticQueue_t s_queue;
static uint8_t s_events[2 * sizeof(robot_rtos_event_t)];

static uint8_t next_event(void* context, uint32_t delay_ms) {
    board_t* board = context;
    robot_rtos_event_t value = {0};
    (void)xQueueReceive(board->events, value, pdMS_TO_TICKS(delay_ms));
    return value[0];
}

static void producer(void* context) {
    board_t* board = context;
    xlink_freertos_notify(board->owner);
    for (unsigned i = 0; i < ROBOT_RTOS_INPUTS; ++i) {
        vTaskDelay(pdMS_TO_TICKS(3U));
        configASSERT(xQueueSend(board->events, robot_rtos_inputs[i], 0) ==
                     pdPASS);
    }
    vTaskSuspend(NULL);
}

static void owner(void* context) {
    board_t* board = context;
    int result = 1;
    if (xlink_freertos_wait(pdMS_TO_TICKS(1000U)) == XLINK_OK &&
        xlink_freertos_wait(0U) == XLINK_TIMEOUT) {
        result = owner_run(next_event, board);
    }
#ifdef XLINK_DEMO_ROBOT
    robot_rtos_event_t sample;
    if (result == 0 &&
        (xQueueReceive(board->events, sample, pdMS_TO_TICKS(1000)) != pdPASS ||
         !robot_rtos_controller(sample))) {
        result = 1;
    }
#endif
    atomic_store_explicit(&board->result, result, memory_order_release);
    vTaskEndScheduler();
}

int main(void) {
    s_board.events =
        xQueueCreateStatic(2, sizeof(robot_rtos_event_t), s_events, &s_queue);
    atomic_init(&s_board.result, 1);
    s_board.owner =
        xTaskCreateStatic(owner, "xlink-owner", configMINIMAL_STACK_SIZE,
                          &s_board, 2, s_owner_stack, &s_owner_task);
    if (s_board.events == NULL || s_board.owner == NULL ||
        xTaskCreateStatic(producer, "events", configMINIMAL_STACK_SIZE,
                          &s_board, 1, s_producer_stack,
                          &s_producer_task) == NULL) {
        return 1;
    }
    vTaskStartScheduler();
    int result = atomic_load_explicit(&s_board.result, memory_order_acquire);
    puts(result == 0 ? "FreeRTOS two-node owner PASS" : "FreeRTOS owner FAIL");
#ifdef XLINK_DEMO_ROBOT
    if (result == 0) {
        puts("FreeRTOS reference controller PASS");
    }
#endif
    return result;
}
