/**
 * \file            main.c
 * \brief           FreeRTOS owner task and queue-driven independent producer
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../owner.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include <stdatomic.h>
#include <stdio.h>

typedef struct {
    owner_storage_t protocol;
    QueueHandle_t events;
    atomic_int result;
} board_t;

static board_t s_board;
static StaticTask_t s_owner_task, s_producer_task;
static StackType_t s_owner_stack[configMINIMAL_STACK_SIZE];
static StackType_t s_producer_stack[configMINIMAL_STACK_SIZE];
static StaticQueue_t s_queue;
static uint8_t s_events[2];

static uint32_t milliseconds(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static uint8_t next_event(void* context, uint32_t delay_ms) {
    board_t* board = context;
    uint8_t value = 0;
    (void)xQueueReceive(board->events, &value, pdMS_TO_TICKS(delay_ms));
    return value;
}

static void producer(void* context) {
    board_t* board = context;
    for (uint8_t i = 1U; i <= 2U; ++i) {
        vTaskDelay(pdMS_TO_TICKS(3U));
        configASSERT(xQueueSend(board->events, &i, 0) == pdPASS);
    }
    vTaskSuspend(NULL);
}

static void owner(void* context) {
    board_t* board = context;
    int result = owner_run(&board->protocol, milliseconds, next_event, board);
    atomic_store_explicit(&board->result, result, memory_order_release);
    vTaskEndScheduler();
}

int main(void) {
    s_board.events = xQueueCreateStatic(2, sizeof(uint8_t), s_events, &s_queue);
    atomic_init(&s_board.result, 1);
    if (s_board.events == NULL ||
        xTaskCreateStatic(owner, "xlink-owner", configMINIMAL_STACK_SIZE,
                          &s_board, 2, s_owner_stack, &s_owner_task) == NULL ||
        xTaskCreateStatic(producer, "events", configMINIMAL_STACK_SIZE,
                          &s_board, 1, s_producer_stack,
                          &s_producer_task) == NULL) {
        return 1;
    }
    vTaskStartScheduler();
    int result = atomic_load_explicit(&s_board.result, memory_order_acquire);
    puts(result == 0 ? "FreeRTOS two-node owner PASS" : "FreeRTOS owner FAIL");
    return result;
}
