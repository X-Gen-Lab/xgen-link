/**
 * \file            executor.c
 * \brief           Bounded Linux epoll, timerfd and eventfd integration
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
#include <xlink/ports/linux/executor.h>

enum {
    WAKE_TAG,
    TIMER_TAG,
    TAG_SLOT_BITS = 16,
    WAIT_BATCH = 16,
    US_PER_SECOND = 1000000,
    NS_PER_US = 1000
};

xlink_status_t xlink_linux_monotonic_us(uint64_t* now_us) {
    if (!now_us) {
        return XLINK_INVALID;
    }
    struct timespec clock;
    if (clock_gettime(CLOCK_MONOTONIC, &clock) < 0 || clock.tv_sec < 0) {
        return XLINK_IO;
    }
    uint64_t micros = (uint64_t)clock.tv_nsec / NS_PER_US;
    if ((uint64_t)clock.tv_sec > (UINT64_MAX - micros) / US_PER_SECOND) {
        return XLINK_EXHAUSTED;
    }
    *now_us = (uint64_t)clock.tv_sec * US_PER_SECOND + micros;
    return XLINK_OK;
}

static bool register_internal(int epoll_fd, int descriptor, uint64_t tag) {
    struct epoll_event event = {.events = EPOLLIN, .data.u64 = tag};
    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, descriptor, &event) == 0;
}

xlink_status_t xlink_linux_executor_init(xlink_linux_executor_t* executor,
                                         xlink_linux_watch_t* slots,
                                         uint16_t slot_count) {
    if (!executor || !slots || !slot_count) {
        return XLINK_INVALID;
    }
    if (executor->slots) {
        return XLINK_BUSY;
    }
    int poll = epoll_create1(EPOLL_CLOEXEC);
    if (poll < 0) {
        return XLINK_IO;
    }
    int timer = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    int wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (timer < 0 || wake < 0 || !register_internal(poll, timer, TIMER_TAG) ||
        !register_internal(poll, wake, WAKE_TAG)) {
        if (wake >= 0) {
            close(wake);
        }
        if (timer >= 0) {
            close(timer);
        }
        close(poll);
        return XLINK_IO;
    }
    for (uint16_t slot = 0; slot < slot_count; ++slot) {
        slots[slot] = (xlink_linux_watch_t){.descriptor = -1};
    }
    *executor = (xlink_linux_executor_t){.slots = slots,
                                         .sequence = executor->sequence,
                                         .slot_count = slot_count,
                                         .epoll_fd = poll,
                                         .timer_fd = timer,
                                         .wake_fd = wake};
    return XLINK_OK;
}

static xlink_linux_watch_t* slot_at(const xlink_linux_executor_t* executor,
                                    uint16_t slot) {
    return executor && executor->slots && slot < executor->slot_count
               ? &executor->slots[slot]
               : NULL;
}

static bool valid_interests(uint32_t interests) {
    return interests && !(interests & ~(uint32_t)(XLINK_LINUX_READABLE |
                                                  XLINK_LINUX_WRITABLE));
}

static xlink_status_t configure(xlink_linux_executor_t* executor,
                                xlink_linux_watch_t* watch, uint16_t slot,
                                int descriptor, uint64_t generation,
                                uint32_t interests, int operation) {
    if (executor->sequence == (UINT64_MAX >> TAG_SLOT_BITS)) {
        return XLINK_EXHAUSTED;
    }
    uint64_t sequence = executor->sequence + 1;
    uint64_t token = (sequence << TAG_SLOT_BITS) | slot;
    struct epoll_event event = {.events = EPOLLRDHUP, .data.u64 = token};
    if (interests & XLINK_LINUX_READABLE) {
        event.events |= EPOLLIN;
    }
    if (interests & XLINK_LINUX_WRITABLE) {
        event.events |= EPOLLOUT;
    }
    if (epoll_ctl(executor->epoll_fd, operation, descriptor, &event) < 0) {
        return errno == EEXIST ? XLINK_BUSY : XLINK_IO;
    }
    *watch = (xlink_linux_watch_t){
        .generation = generation, .token = token, .descriptor = descriptor};
    executor->sequence = sequence;
    return XLINK_OK;
}

xlink_status_t xlink_linux_executor_watch(xlink_linux_executor_t* executor,
                                          uint16_t slot, int descriptor,
                                          uint64_t generation,
                                          uint32_t interests) {
    xlink_linux_watch_t* watch = slot_at(executor, slot);
    if (!watch || descriptor < 0 || !generation ||
        !valid_interests(interests)) {
        return XLINK_INVALID;
    }
    if (watch->token) {
        return XLINK_BUSY;
    }
    if (generation <= watch->generation) {
        return XLINK_DENIED;
    }
    int flags = fcntl(descriptor, F_GETFL);
    if (flags < 0) {
        return XLINK_IO;
    }
    if (!(flags & O_NONBLOCK)) {
        return XLINK_INVALID;
    }
    return configure(executor, watch, slot, descriptor, generation, interests,
                     EPOLL_CTL_ADD);
}

xlink_status_t xlink_linux_executor_change(xlink_linux_executor_t* executor,
                                           uint16_t slot, uint64_t generation,
                                           uint32_t interests) {
    xlink_linux_watch_t* watch = slot_at(executor, slot);
    if (!watch || !generation || !valid_interests(interests)) {
        return XLINK_INVALID;
    }
    if (!watch->token || generation != watch->generation) {
        return XLINK_DENIED;
    }
    return configure(executor, watch, slot, watch->descriptor, generation,
                     interests, EPOLL_CTL_MOD);
}

xlink_status_t xlink_linux_executor_unwatch(xlink_linux_executor_t* executor,
                                            uint16_t slot,
                                            uint64_t generation) {
    xlink_linux_watch_t* watch = slot_at(executor, slot);
    if (!watch || !generation) {
        return XLINK_INVALID;
    }
    if (!watch->token || generation != watch->generation) {
        return XLINK_DENIED;
    }
    if (epoll_ctl(executor->epoll_fd, EPOLL_CTL_DEL, watch->descriptor, NULL) <
        0) {
        return XLINK_IO;
    }
    *watch = (xlink_linux_watch_t){.generation = generation, .descriptor = -1};
    return XLINK_OK;
}

static uint32_t ready_mask(uint32_t flags) {
    uint32_t result = 0;
    if (flags & EPOLLIN) {
        result |= XLINK_LINUX_READABLE;
    }
    if (flags & EPOLLOUT) {
        result |= XLINK_LINUX_WRITABLE;
    }
    if (flags & (EPOLLHUP | EPOLLRDHUP)) {
        result |= XLINK_LINUX_HANGUP;
    }
    if (flags & EPOLLERR) {
        result |= XLINK_LINUX_ERROR;
    }
    return result;
}

static xlink_status_t arm(const xlink_linux_executor_t* executor,
                          uint64_t deadline_us, bool* due) {
    uint64_t now;
    xlink_status_t status = xlink_linux_monotonic_us(&now);
    if (status != XLINK_OK) {
        return status;
    }
    struct itimerspec timer = {0};
    *due = deadline_us != XLINK_LINUX_NO_DEADLINE && now >= deadline_us;
    if (!*due && deadline_us != XLINK_LINUX_NO_DEADLINE) {
        uint64_t seconds = deadline_us / US_PER_SECOND;
        time_t whole = (time_t)seconds;
        if (whole < 0 || (uint64_t)whole != seconds) {
            return XLINK_NO_SPACE;
        }
        timer.it_value.tv_sec = whole;
        timer.it_value.tv_nsec =
            (long)(deadline_us % US_PER_SECOND) * NS_PER_US;
    }
    if (timerfd_settime(executor->timer_fd, TFD_TIMER_ABSTIME, &timer, NULL) <
        0) {
        return errno == EINTR ? XLINK_BUSY : XLINK_IO;
    }
    return XLINK_OK;
}

xlink_status_t xlink_linux_executor_wait(xlink_linux_executor_t* executor,
                                         uint64_t deadline_us,
                                         xlink_linux_ready_t* ready,
                                         uint16_t capacity,
                                         xlink_linux_wait_t* result) {
    if (!executor || !executor->slots || !ready || !capacity || !result) {
        return XLINK_INVALID;
    }
    bool due;
    xlink_status_t status = arm(executor, deadline_us, &due);
    if (status != XLINK_OK) {
        return status;
    }
    struct epoll_event events[WAIT_BATCH];
    int limit = capacity < WAIT_BATCH - 2 ? (int)capacity + 2 : WAIT_BATCH;
    int count = epoll_wait(executor->epoll_fd, events, limit, due ? 0 : -1);
    if (count < 0) {
        return errno == EINTR ? XLINK_BUSY : XLINK_IO;
    }
    xlink_linux_wait_t answer = {0};
    status = xlink_linux_monotonic_us(&answer.now_us);
    if (status != XLINK_OK) {
        return status;
    }
    answer.deadline =
        deadline_us != XLINK_LINUX_NO_DEADLINE && answer.now_us >= deadline_us;
    /* Clear one coalesced event per internal descriptor on this wait. The
     * absolute timer is always rearmed at the next call, which clears it. */
    for (int i = 0; i < count; ++i) {
        if (events[i].data.u64 == WAKE_TAG) {
            uint64_t pending;
            ssize_t got = read(executor->wake_fd, &pending, sizeof(pending));
            if (got < 0 && (errno == EAGAIN || errno == EINTR)) {
                continue;
            }
            if (got != (ssize_t)sizeof(pending)) {
                return XLINK_IO;
            }
            answer.wake = pending != 0;
        }
    }
    for (int i = 0; i < count && answer.count < capacity; ++i) {
        uint64_t token = events[i].data.u64;
        if (token <= TIMER_TAG) {
            continue;
        }
        uint16_t slot = (uint16_t)token;
        const xlink_linux_watch_t* watch = slot_at(executor, slot);
        uint32_t flags = ready_mask(events[i].events);
        if (watch && watch->token == token && flags) {
            ready[answer.count++] =
                (xlink_linux_ready_t){.generation = watch->generation,
                                      .token = token,
                                      .events = flags,
                                      .slot = slot};
        }
    }
    *result = answer;
    return XLINK_OK;
}

bool xlink_linux_executor_matches(const xlink_linux_executor_t* executor,
                                  const xlink_linux_ready_t* ready) {
    const xlink_linux_watch_t* watch =
        ready ? slot_at(executor, ready->slot) : NULL;
    return watch && watch->token && watch->token == ready->token &&
           watch->generation == ready->generation;
}

int xlink_linux_executor_wake_fd(const xlink_linux_executor_t* executor) {
    return executor && executor->slots ? executor->wake_fd : -1;
}

xlink_status_t xlink_linux_executor_wake(int wake_fd) {
    if (wake_fd < 0) {
        return XLINK_INVALID;
    }
    uint64_t wake = 1;
    ssize_t written = write(wake_fd, &wake, sizeof(wake));
    if (written == (ssize_t)sizeof(wake) || (written < 0 && errno == EAGAIN)) {
        return XLINK_OK;
    }
    return written < 0 && errno == EINTR ? XLINK_BUSY : XLINK_IO;
}

xlink_status_t xlink_linux_executor_deinit(xlink_linux_executor_t* executor) {
    if (!executor || !executor->slots) {
        return XLINK_INVALID;
    }
    int poll = close(executor->epoll_fd);
    int timer = close(executor->timer_fd);
    int wake = close(executor->wake_fd);
    /* A caller can retain a ready view while reopening this same waiter. */
    *executor = (xlink_linux_executor_t){.sequence = executor->sequence};
    return poll || timer || wake ? XLINK_IO : XLINK_OK;
}
