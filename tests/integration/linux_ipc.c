/**
 * \file            linux_ipc.c
 * \brief           Exercise a shared queue across real Linux processes
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xlink/ports/linux/ipc.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

typedef struct {
    unsigned observations;
    bool blocked;
    uint8_t expected;
} observation_t;

static xlink_status_t observe(void* context, const xlink_record_t* record) {
    observation_t* observed = context;
    CHECK(record->first_us == 11 && record->deadline_us == 40);
    CHECK(record->size == 1 && record->data[0] == observed->expected);
    ++observed->observations;
    return observed->blocked ? XLINK_BUSY : XLINK_OK;
}

static void notify(int fd) {
    CHECK(write(fd, "!", 1) == 1);
}

static void await(int fd) {
    char code;
    CHECK(read(fd, &code, 1) == 1 && code == '!');
}

static void inspect_peer(xlink_linux_ipc_t writer,
                         const xlink_linux_ipc_config_t* config, int signal,
                         int reply) {
    CHECK(xlink_linux_ipc_close(&writer) == XLINK_OK);
    xlink_linux_ipc_t reader = {0};
    CHECK(xlink_linux_ipc_attach(&reader, config, XLINK_LINUX_IPC_CONSUMER) ==
          XLINK_OK);
    xlink_linux_ipc_t duplicate = {0};
    CHECK(xlink_linux_ipc_attach(&duplicate, config,
                                 XLINK_LINUX_IPC_CONSUMER) == XLINK_BUSY);
    observation_t observed = {.expected = 17, .blocked = true};
    await(signal);
    CHECK(xlink_linux_ipc_rx_step(&reader, 10, observe, &observed) ==
              XLINK_BUSY &&
          !observed.observations);
    CHECK(xlink_linux_ipc_rx_step(&reader, 12, observe, &observed) ==
              XLINK_BUSY &&
          observed.observations == 1);
    notify(reply);

    await(signal);
    observed.blocked = false;
    CHECK(xlink_linux_ipc_rx_step(&reader, 13, observe, &observed) ==
              XLINK_OK &&
          observed.observations == 2);
    observed.expected = 18;
    CHECK(xlink_linux_ipc_rx_step(&reader, 15, observe, &observed) ==
              XLINK_OK &&
          observed.observations == 3);
    CHECK(xlink_linux_ipc_close(&reader) == XLINK_OK);
    notify(reply);

    await(signal);
    CHECK(xlink_linux_ipc_attach(&reader, config, XLINK_LINUX_IPC_CONSUMER) ==
          XLINK_OK);
    observed.expected = 19;
    CHECK(xlink_linux_ipc_rx_step(&reader, 39, observe, &observed) ==
              XLINK_OK &&
          observed.observations == 4);
    CHECK(xlink_linux_ipc_rx_step(&reader, 40, observe, &observed) ==
          XLINK_TIMEOUT);
    CHECK(xlink_linux_ipc_rx_step(&reader, 41, observe, &observed) ==
              XLINK_NOT_FOUND &&
          observed.observations == 4);
    CHECK(xlink_linux_ipc_close(&reader) == XLINK_OK);
    _exit(0);
}

int main(void) {
    size_t bytes = 73;
    CHECK(xlink_linux_ipc_bytes(3, 16, &bytes) == XLINK_INVALID && bytes == 73);
    CHECK(xlink_linux_ipc_bytes(2, 16, &bytes) == XLINK_OK && bytes > 32);
    char name[48];
    CHECK(snprintf(name, sizeof(name), "/xlink-ipc-test-%ld", (long)getpid()) >
          0);
    const xlink_linux_ipc_config_t config = {name, 541, 2, 16};
    xlink_linux_ipc_t writer = {0};
    CHECK(xlink_linux_ipc_create(&writer, &config, XLINK_LINUX_IPC_PRODUCER) ==
          XLINK_OK);
    xlink_linux_ipc_t duplicate = {0};
    CHECK(xlink_linux_ipc_create(&duplicate, &config,
                                 XLINK_LINUX_IPC_PRODUCER) == XLINK_BUSY);
    CHECK(xlink_linux_ipc_attach(&duplicate, &config,
                                 XLINK_LINUX_IPC_PRODUCER) == XLINK_BUSY);
    CHECK(xlink_linux_ipc_unlink(&config) == XLINK_BUSY);

    xlink_linux_ipc_config_t wrong = config;
    wrong.generation++;
    CHECK(xlink_linux_ipc_attach(&duplicate, &wrong,
                                 XLINK_LINUX_IPC_CONSUMER) == XLINK_DENIED);
    wrong = config;
    wrong.max_record = 15;
    CHECK(xlink_linux_ipc_attach(&duplicate, &wrong,
                                 XLINK_LINUX_IPC_CONSUMER) == XLINK_DENIED);

    int to_peer[2], from_peer[2];
    CHECK(pipe(to_peer) == 0 && pipe(from_peer) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        CHECK(close(to_peer[1]) == 0 && close(from_peer[0]) == 0);
        inspect_peer(writer, &config, to_peer[0], from_peer[1]);
    }
    CHECK(close(to_peer[0]) == 0 && close(from_peer[1]) == 0);
    uint8_t payload = 17;
    const xlink_record_t record = {&payload, 1, 11, 40};
    CHECK(xlink_linux_ipc_submit(&writer, &record, 11) == XLINK_OK);
    ++payload;
    CHECK(xlink_linux_ipc_submit(&writer, &record, 11) == XLINK_OK);
    ++payload;
    notify(to_peer[1]);
    await(from_peer[0]);
    CHECK(xlink_linux_ipc_submit(&writer, &record, 12) == XLINK_BUSY);
    notify(to_peer[1]);
    await(from_peer[0]);
    CHECK(xlink_linux_ipc_submit(&writer, &record, 18) == XLINK_OK);
    ++payload;
    CHECK(xlink_linux_ipc_submit(&writer, &record, 18) == XLINK_OK);
    notify(to_peer[1]);
    CHECK(close(to_peer[1]) == 0 && close(from_peer[0]) == 0);
    int outcome;
    CHECK(waitpid(child, &outcome, 0) == child && WIFEXITED(outcome) &&
          WEXITSTATUS(outcome) == 0);

    CHECK(xlink_linux_ipc_close(&writer) == XLINK_OK);
    CHECK(xlink_linux_ipc_unlink(&config) == XLINK_OK);
    wrong = config;
    wrong.generation++;
    CHECK(xlink_linux_ipc_create(&writer, &wrong, XLINK_LINUX_IPC_PRODUCER) ==
          XLINK_OK);
    CHECK(xlink_linux_ipc_attach(&duplicate, &config,
                                 XLINK_LINUX_IPC_CONSUMER) == XLINK_DENIED);
    CHECK(xlink_linux_ipc_close(&writer) == XLINK_OK);
    CHECK(xlink_linux_ipc_unlink(&wrong) == XLINK_OK &&
          xlink_linux_ipc_unlink(&wrong) == XLINK_NOT_FOUND);
    return 0;
}
