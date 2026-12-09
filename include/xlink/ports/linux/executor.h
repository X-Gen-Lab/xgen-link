/**
 * \file            executor.h
 * \brief           Linux descriptor readiness and monotonic deadline wait
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_PORTS_LINUX_EXECUTOR_H
#define XLINK_PORTS_LINUX_EXECUTOR_H

#include <stdbool.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief A wait without an armed monotonic deadline. */
#define XLINK_LINUX_NO_DEADLINE UINT64_MAX

/** \brief Readable and writable are selectable. Fault and hangup are reported
 * regardless of the selected interests. Readiness only permits a driver
 * attempt. The provider remains responsible for completion evidence.
 */
typedef enum {
    XLINK_LINUX_READABLE = 1U,
    XLINK_LINUX_WRITABLE = 2U,
    XLINK_LINUX_HANGUP = 4U,
    XLINK_LINUX_ERROR = 8U
} xlink_linux_interest_t;

/** \brief One caller-owned watch slot. Fields are private. */
typedef struct {
    uint64_t generation;
    uint64_t token;
    int descriptor;
} xlink_linux_watch_t;

/** \brief The single-owner Linux waiter. Zero before first init. Fields are
 * private. The watch table lives through deinit. Nothing holds client data.
 */
typedef struct {
    xlink_linux_watch_t* slots;
    uint64_t sequence;
    uint16_t slot_count;
    int epoll_fd;
    int timer_fd;
    int wake_fd;
} xlink_linux_executor_t;

/** \brief A watch observed through its exact Linux registration. Use
 * xlink_linux_executor_matches with the originating waiter before acting after
 * a watch table change or reopening the waiter.
 */
typedef struct {
    uint64_t generation;
    uint64_t token;
    uint32_t events;
    uint16_t slot;
} xlink_linux_ready_t;

/** \brief One wait result. now_us uses CLOCK_MONOTONIC. Coalesced wakeups
 * mean work may be ready. deadline means the supplied deadline was reached.
 */
typedef struct {
    uint64_t now_us;
    uint16_t count;
    bool wake;
    bool deadline;
} xlink_linux_wait_t;

/** \brief Read CLOCK_MONOTONIC in whole microseconds. Failure leaves output
 * intact. Absolute deadlines given to the waiter use the same domain.
 */
xlink_status_t xlink_linux_monotonic_us(uint64_t* now_us);

/** \brief Initialize a level-triggered waiter with caller watch storage.
 * The library owns the epoll, timerfd and eventfd until deinit. Failure
 * releases any partially opened descriptors and preserves watch storage.
 */
xlink_status_t xlink_linux_executor_init(xlink_linux_executor_t* executor,
                                         xlink_linux_watch_t* slots,
                                         uint16_t slot_count);

/** \brief Watch a borrowed nonblocking descriptor. A slot requires a
 * nonzero generation greater than its previous generation in this waiter.
 * Watch the same descriptor once. Retain it through unwatch.
 */
xlink_status_t xlink_linux_executor_watch(xlink_linux_executor_t* executor,
                                          uint16_t slot, int descriptor,
                                          uint64_t generation,
                                          uint32_t interests);

/** \brief Update interests for the same descriptor and generation. A
 * successful update invalidates previously reported readiness for the slot.
 */
xlink_status_t xlink_linux_executor_change(xlink_linux_executor_t* executor,
                                           uint16_t slot, uint64_t generation,
                                           uint32_t interests);

/** \brief Remove the exact generation's watch. Stop dispatch after OK.
 * The caller retains descriptor ownership. A replaced watch returns DENIED.
 */
xlink_status_t xlink_linux_executor_unwatch(xlink_linux_executor_t* executor,
                                            uint16_t slot, uint64_t generation);

/** \brief Wait for a descriptor, wake or absolute deadline. A due deadline
 * polls without blocking. At most capacity entries are published per wait.
 * Undelivered level-triggered readiness can be reported on a later wait.
 * EINTR reports BUSY and preserves outputs. An OK result can be empty.
 */
xlink_status_t xlink_linux_executor_wait(xlink_linux_executor_t* executor,
                                         uint64_t deadline_us,
                                         xlink_linux_ready_t* ready,
                                         uint16_t capacity,
                                         xlink_linux_wait_t* result);

/** \brief Check that recorded readiness still names the active registration. */
bool xlink_linux_executor_matches(const xlink_linux_executor_t* executor,
                                  const xlink_linux_ready_t* ready);

/** \brief A borrowed eventfd, or -1 when inactive. Hand out this value only
 * to producers that are fenced before waiter deinit. Keep it live while
 * a producer can write. The descriptor remains owned by the waiter.
 */
int xlink_linux_executor_wake_fd(const xlink_linux_executor_t* executor);

/** \brief Signal a borrowed waiter eventfd. Concurrent producers may call
 * from thread context. An already full counter is a pending wake and OK.
 * An interrupted write returns BUSY for a retry by the producer.
 */
xlink_status_t xlink_linux_executor_wake(int wake_fd);

/** \brief Release the waiter after fencing all wait and wake users. Client
 * descriptors remain open. Linux close failure returns IO on a closed waiter.
 */
xlink_status_t xlink_linux_executor_deinit(xlink_linux_executor_t* executor);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_LINUX_EXECUTOR_H */
