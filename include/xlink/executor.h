/**
 * \file            executor.h
 * \brief           Cooperative scheduling across one runtime and its endpoints
 * \author          X-Gen Lab
 */
#ifndef XLINK_EXECUTOR_H
#define XLINK_EXECUTOR_H

#include <xlink/messaging.h>
#include <xlink/runtime.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Caller-owned scheduling cursor. Initialize before use. */
typedef struct {
    xlink_runtime_t* runtime;
    xlink_messenger_t* const* endpoints;
    size_t count;
    size_t cursor;
    bool active;
} xlink_executor_t;

/** \brief           Bind a stable, optional endpoint array and a live runtime.
 *                   The serialized owner keeps them alive until the last step.
 */
xlink_status_t xlink_executor_init(xlink_executor_t* executor,
                                   xlink_runtime_t* runtime,
                                   xlink_messenger_t* const* endpoints,
                                   size_t count);

/** \brief           Rotate between delivery maintenance and network work.
 * \details         Each visit, including an idle poll, costs one budget unit;
 *                  used returns actual attempts. Time is monotonic modulo 2^32
 *                  milliseconds. Reentrant calls return BUSY. I/O readiness
 *                  and driver work have separate product-defined budgets.
 */
xlink_status_t xlink_executor_step(xlink_executor_t* executor, uint32_t now_ms,
                                   size_t budget, size_t* used);

/** \brief           Earliest relative protocol deadline in milliseconds.
 *                   False means the owner may wait for an external event. */
bool xlink_executor_deadline(const xlink_executor_t* executor, uint32_t now_ms,
                             uint32_t* delay_ms);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_EXECUTOR_H */
