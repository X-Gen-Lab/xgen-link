/**
 * \file            wake.h
 * \brief           Zephyr semaphore wake for the XLink owner
 * \author          X-Gen Lab
 */
#ifndef XLINK_PORTS_ZEPHYR_WAKE_H
#define XLINK_PORTS_ZEPHYR_WAKE_H

#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Latch a wake from an ISR or thread.
 * Pass an initialized product-owned binary semaphore as context. Its storage
 * outlives producers. No protocol work runs in this callback.
 */
void xlink_zephyr_notify(void* semaphore);

/** \brief Wait on the owner thread for at most the given milliseconds.
 * A zero timeout polls. Wake interest survives signals before the wait.
 * Values outside the configured kernel timeout range are invalid.
 */
xlink_status_t xlink_zephyr_wait(void* semaphore, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_ZEPHYR_WAKE_H */
