/**
 * \file            linux_executor.c
 * \brief           Linux readiness, generation and deadline contracts
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xlink/ports/linux/executor.h>
#ifdef XLINK_TEST_SYSTEM_OWNER
#include <xlink/runtime/system.h>
#endif

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

static void readiness_and_generation(void) {
    int pipe_fd[2];
    CHECK(pipe2(pipe_fd, O_NONBLOCK | O_CLOEXEC) == 0);
    xlink_linux_executor_t executor = {0};
    xlink_linux_watch_t slots[2];
    CHECK(xlink_linux_executor_init(&executor, slots, 2) == XLINK_OK);
    CHECK(xlink_linux_executor_watch(&executor, 1, pipe_fd[0], 9,
                                     XLINK_LINUX_READABLE) == XLINK_OK);
    CHECK(xlink_linux_executor_watch(&executor, 0, pipe_fd[0], 3,
                                     XLINK_LINUX_READABLE) == XLINK_BUSY);
    CHECK(write(pipe_fd[1], "x", 1) == 1);
    xlink_linux_ready_t ready;
    xlink_linux_wait_t result;
    CHECK(xlink_linux_executor_wait(&executor, XLINK_LINUX_NO_DEADLINE, &ready,
                                    1, &result) == XLINK_OK);
    CHECK(result.count == 1 && ready.slot == 1 && ready.generation == 9 &&
          ready.events == XLINK_LINUX_READABLE);
    CHECK(xlink_linux_executor_matches(&executor, &ready));
    CHECK(xlink_linux_executor_change(&executor, 1, 9, XLINK_LINUX_READABLE) ==
          XLINK_OK);
    CHECK(!xlink_linux_executor_matches(&executor, &ready));
    CHECK(xlink_linux_executor_unwatch(&executor, 1, 9) == XLINK_OK);
    CHECK(xlink_linux_executor_watch(&executor, 1, pipe_fd[0], 9,
                                     XLINK_LINUX_READABLE) == XLINK_DENIED);
    CHECK(xlink_linux_executor_watch(&executor, 1, pipe_fd[0], 10,
                                     XLINK_LINUX_READABLE) == XLINK_OK);
    CHECK(xlink_linux_executor_unwatch(&executor, 1, 9) == XLINK_DENIED &&
          !xlink_linux_executor_matches(&executor, &ready));

    int wake = xlink_linux_executor_wake_fd(&executor);
    CHECK(wake >= 0 && xlink_linux_executor_wake(wake) == XLINK_OK &&
          xlink_linux_executor_wake(wake) == XLINK_OK);
    CHECK(xlink_linux_executor_wait(&executor, XLINK_LINUX_NO_DEADLINE, &ready,
                                    1, &result) == XLINK_OK);
    CHECK(result.count == 1 && result.wake && ready.generation == 10 &&
          xlink_linux_executor_matches(&executor, &ready));
    char input;
    CHECK(read(pipe_fd[0], &input, 1) == 1 && input == 'x');

    uint64_t now;
    CHECK(xlink_linux_monotonic_us(&now) == XLINK_OK);
    CHECK(xlink_linux_executor_wait(&executor, now + 3000, &ready, 1,
                                    &result) == XLINK_OK);
    CHECK(result.deadline && !result.wake && !result.count &&
          result.now_us >= now + 3000);
    CHECK(xlink_linux_executor_wait(&executor, now, &ready, 1, &result) ==
              XLINK_OK &&
          result.deadline && !result.count);
    CHECK(close(pipe_fd[1]) == 0);
    CHECK(xlink_linux_executor_wait(&executor, XLINK_LINUX_NO_DEADLINE, &ready,
                                    1, &result) == XLINK_OK);
    CHECK(result.count == 1 && (ready.events & XLINK_LINUX_HANGUP));
    CHECK(xlink_linux_executor_deinit(&executor) == XLINK_OK);
    CHECK(xlink_linux_executor_init(&executor, slots, 2) == XLINK_OK);
    CHECK(xlink_linux_executor_watch(&executor, 1, pipe_fd[0], 10,
                                     XLINK_LINUX_READABLE) == XLINK_OK);
    CHECK(!xlink_linux_executor_matches(&executor, &ready));
    CHECK(xlink_linux_executor_deinit(&executor) == XLINK_OK);
    CHECK(fcntl(pipe_fd[0], F_GETFD) >= 0 && close(pipe_fd[0]) == 0);
}

static void bind_udp(int fd, struct sockaddr_in* address) {
    *address = (struct sockaddr_in){.sin_family = AF_INET,
                                    .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    CHECK(bind(fd, (const struct sockaddr*)address, sizeof(*address)) == 0);
    socklen_t length = sizeof(*address);
    CHECK(getsockname(fd, (struct sockaddr*)address, &length) == 0);
}

static void independent_udp_readiness(void) {
    int udp_flags = SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC;
    int links[2] = {socket(AF_INET, udp_flags, IPPROTO_UDP),
                    socket(AF_INET, udp_flags, IPPROTO_UDP)};
    int source = socket(AF_INET, udp_flags, IPPROTO_UDP);
    CHECK(links[0] >= 0 && links[1] >= 0 && source >= 0);
    struct sockaddr_in addresses[2];
    xlink_linux_executor_t executor = {0};
    xlink_linux_watch_t slots[2];
    CHECK(xlink_linux_executor_init(&executor, slots, 2) == XLINK_OK);
    for (uint16_t i = 0; i < 2; ++i) {
        bind_udp(links[i], &addresses[i]);
        CHECK(xlink_linux_executor_watch(&executor, i, links[i], i + 1,
                                         XLINK_LINUX_READABLE) == XLINK_OK);
        CHECK(sendto(source, "r", 1, 0, (const struct sockaddr*)&addresses[i],
                     sizeof(addresses[i])) == 1);
    }
    xlink_linux_ready_t ready[2];
    xlink_linux_wait_t result;
    CHECK(xlink_linux_executor_wait(&executor, XLINK_LINUX_NO_DEADLINE, ready,
                                    2, &result) == XLINK_OK);
    CHECK(result.count == 2 && ready[0].slot != ready[1].slot);
    CHECK(xlink_linux_executor_unwatch(&executor, 0, 1) == XLINK_OK &&
          close(links[0]) == 0);
    CHECK(xlink_linux_executor_wait(&executor, XLINK_LINUX_NO_DEADLINE, ready,
                                    2, &result) == XLINK_OK);
    CHECK(result.count == 1 && ready[0].slot == 1 && ready[0].generation == 2 &&
          xlink_linux_executor_matches(&executor, &ready[0]));
    char input;
    CHECK(recv(links[1], &input, 1, 0) == 1 && input == 'r');

    /* The removed endpoint leaves a closed local UDP peer. Observe its ICMP
     * refusal on one watch while the other channel remains independently live.
     */
    int failed = socket(AF_INET, udp_flags, IPPROTO_UDP);
    CHECK(failed >= 0 && connect(failed, (const struct sockaddr*)&addresses[0],
                                 sizeof(addresses[0])) == 0);
    CHECK(xlink_linux_executor_watch(&executor, 0, failed, 3,
                                     XLINK_LINUX_READABLE) == XLINK_OK);
    CHECK(send(failed, "x", 1, 0) == 1);
    CHECK(sendto(source, "s", 1, 0, (const struct sockaddr*)&addresses[1],
                 sizeof(addresses[1])) == 1);
    uint64_t now;
    CHECK(xlink_linux_monotonic_us(&now) == XLINK_OK);
    bool fault = false, alive = false;
    for (unsigned attempt = 0; attempt < 2 && !(fault && alive); ++attempt) {
        CHECK(xlink_linux_executor_wait(&executor, now + 500000, ready, 2,
                                        &result) == XLINK_OK);
        for (uint16_t i = 0; i < result.count; ++i) {
            if (ready[i].slot == 0) {
                CHECK(ready[i].generation == 3 &&
                      (ready[i].events & XLINK_LINUX_ERROR));
                CHECK(recv(failed, &input, 1, 0) < 0 && errno == ECONNREFUSED);
                fault = true;
            } else {
                CHECK(ready[i].generation == 2 &&
                      (ready[i].events & XLINK_LINUX_READABLE));
                CHECK(recv(links[1], &input, 1, 0) == 1 && input == 's');
                alive = true;
            }
        }
    }
    CHECK(fault && alive &&
          xlink_linux_executor_unwatch(&executor, 0, 3) == XLINK_OK &&
          close(failed) == 0);
    CHECK(xlink_linux_executor_deinit(&executor) == XLINK_OK);
    CHECK(close(links[1]) == 0 && close(source) == 0);
}

#ifdef XLINK_TEST_SYSTEM_OWNER
typedef struct {
    xlink_linux_executor_t* waiter;
    int fd;
    unsigned received;
} owner_input_t;

static uint64_t owner_clock(void* context) {
    (void)context;
    uint64_t us = 0;
    CHECK(xlink_linux_monotonic_us(&us) == XLINK_OK);
    return us;
}

static xlink_status_t owner_read(void* context, uint64_t now) {
    (void)now;
    owner_input_t* input = context;
    char byte;
    const ssize_t size = read(input->fd, &byte, 1);
    if (size == 1 && byte == 'v') {
        ++input->received;
        return XLINK_OK;
    }
    return size < 0 && errno == EAGAIN ? XLINK_BUSY : XLINK_IO;
}

static xlink_status_t owner_fence(void* context) {
    owner_input_t* input = context;
    return xlink_linux_executor_unwatch(input->waiter, 0, 6);
}

static void wake_system_owner(void) {
    int pipe_fd[2];
    CHECK(pipe2(pipe_fd, O_NONBLOCK | O_CLOEXEC) == 0);
    xlink_linux_executor_t waiter = {0};
    xlink_linux_watch_t watch;
    CHECK(xlink_linux_executor_init(&waiter, &watch, 1) == XLINK_OK);
    CHECK(xlink_linux_executor_watch(&waiter, 0, pipe_fd[0], 6,
                                     XLINK_LINUX_READABLE) == XLINK_OK);
    owner_input_t input = {.waiter = &waiter, .fd = pipe_fd[0]};
    const xlink_system_stage_ops_t ops = {.fence = owner_fence};
    const xlink_system_stage_t stage = {&ops, &input};
    const xlink_exec_task_t task = {.run = owner_read,
                                    .context = &input,
                                    .wcet_us = 100000,
                                    .stage = 0,
                                    .service = XLINK_EXEC_REALTIME,
                                    .flags = XLINK_EXEC_RX};
    const xlink_deployment_t plan = {.stages = &stage,
                                     .stage_count = 1,
                                     .tasks = &task,
                                     .task_count = 1,
                                     .generation = 12,
                                     .now = owner_clock,
                                     .scan_us = 100000};
    xlink_exec_slot_t slot;
    xlink_workspace_t memory = {.tasks = &slot, .task_capacity = 1};
    xlink_system_t system = {0};
    const xlink_exec_budget_t budget = {
        .max_work_items = 1, .max_cpu_us = 500000, .max_rx_records = 1};
    CHECK(xlink_system_init(&system, &plan, &memory) == XLINK_OK);
    CHECK(xlink_system_start(&system) == XLINK_OK);
    xlink_exec_result_t work;
    CHECK(xlink_system_poll(&system, &budget, &work) == XLINK_OK &&
          !work.work_items);
    CHECK(write(pipe_fd[1], "v", 1) == 1);
    xlink_linux_ready_t ready;
    xlink_linux_wait_t waited;
    CHECK(xlink_linux_executor_wait(&waiter, owner_clock(NULL) + 500000, &ready,
                                    1, &waited) == XLINK_OK);
    CHECK(waited.count == 1 && xlink_linux_executor_matches(&waiter, &ready));
    CHECK(xlink_system_wake(&system, ready.slot, ready.generation) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_system_wake(&system, ready.slot, plan.generation) == XLINK_OK);
    CHECK(xlink_system_poll(&system, &budget, &work) == XLINK_OK &&
          work.work_items == 1 && work.rx_records == 1 && input.received == 1);
    CHECK(xlink_system_stop(&system) == XLINK_OK &&
          !xlink_linux_executor_matches(&waiter, &ready));
    CHECK(xlink_linux_executor_deinit(&waiter) == XLINK_OK);
    CHECK(close(pipe_fd[0]) == 0 && close(pipe_fd[1]) == 0);
}
#endif

int main(void) {
    readiness_and_generation();
    independent_udp_readiness();
#ifdef XLINK_TEST_SYSTEM_OWNER
    wake_system_owner();
#endif
    return 0;
}
