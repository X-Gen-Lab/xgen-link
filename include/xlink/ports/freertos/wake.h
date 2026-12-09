/**
 * \file            wake.h
 * \brief           FreeRTOS task notifications for the XLink owner
 * \author          X-Gen Lab
 */
#ifndef XLINK_PORTS_FREERTOS_WAKE_H
#define XLINK_PORTS_FREERTOS_WAKE_H

#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Signal the live owner task from task context.
 * Pass its FreeRTOS task handle as context. Notification index zero is
 * dedicated to wake hints. Event data travels in a product-owned queue.
 */
void xlink_freertos_notify(void* owner_task);

/** \brief Latch an owner wake and request a scheduler yield from an IRQ.
 * Use only a FreeRTOS syscall-safe interrupt priority. Fence all producers
 * before a task handle can be deleted or reused.
 */
void xlink_freertos_notify_from_isr(void* owner_task);

/** \brief Consume a wake from the current owner task.
 * Timeout is in native ticks. Zero polls. Infinite and unrepresentable
 * values are invalid. Check work readiness again after the wake.
 */
xlink_status_t xlink_freertos_wait(uint32_t ticks);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_FREERTOS_WAKE_H */
