/**
 * \file            test_shared_memory.c
 * \brief           SPSC packet ownership across independent process mappings
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include <xlink/runtime.h>
#include <xlink/shared_memory.h>

#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(v)                                                               \
    do {                                                                       \
        if (!(v)) {                                                            \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #v);            \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { SLOTS = 3, MTU = 31, PACKETS = 2048, PAYLOAD_BYTES = 19 };

typedef struct {
    xlink_shm_t* reply;
    unsigned count;
    bool busy_once;
} delivery_t;

/* Different bytes in each slot expose stale or partial publication. */
static void payload(unsigned sequence, uint8_t* packet) {
    packet[0] = (uint8_t)sequence;
    packet[1] = (uint8_t)(sequence >> 8U);
    for (size_t i = 2; i < PAYLOAD_BYTES; ++i) {
        packet[i] = (uint8_t)(sequence * 17U + i);
    }
}

static xlink_status_t receive(void* context, uint32_t neighbor,
                              const uint8_t* packet, size_t size) {
    delivery_t* state = context;
    if (state->busy_once) {
        state->busy_once = false;
        return XLINK_BUSY;
    }
    uint8_t expected[PAYLOAD_BYTES];
    payload(state->count, expected);
    if (neighbor != (state->reply == NULL ? 2U : 1U) ||
        size != sizeof(expected) || memcmp(expected, packet, size) != 0) {
        return XLINK_CORRUPT;
    }
    if (state->reply != NULL) {
        xlink_status_t status =
            xlink_shm_send(state->reply, 1, packet, size, 2);
        if (status != XLINK_OK) {
            return status;
        }
    }
    ++state->count;
    return XLINK_OK;
}

static time_t seconds(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0;
    }
    return time.tv_sec;
}

typedef struct {
    xlink_runtime_t* runtime;
    uint16_t id;
    bool delivered;
} endpoint_t;

static xlink_status_t send_data(endpoint_t* endpoint) {
    const uint8_t body[] = {0, (uint8_t)endpoint->id, 0xa5};
    const xlink_msg_t message = {.source = endpoint->id,
                                 .destination = (uint16_t)(3U - endpoint->id),
                                 .session = 100U + endpoint->id,
                                 .sequence = endpoint->id,
                                 .port = 0x301,
                                 .hops = 2,
                                 .type = XLINK_DATA,
                                 .priority = 3,
                                 .payload = body,
                                 .payload_len = sizeof(body)};
    return xlink_runtime_send(endpoint->runtime, &message);
}

static xlink_status_t accept_data(void* context, const xlink_msg_t* message,
                                  uint32_t now_ms) {
    (void)now_ms;
    endpoint_t* endpoint = context;
    uint16_t peer = (uint16_t)(3U - endpoint->id);
    const uint8_t expected[] = {0, (uint8_t)peer, 0xa5};
    if (endpoint->delivered || message->type != XLINK_DATA ||
        message->source != peer || message->destination != endpoint->id ||
        message->session != 100U + peer || message->sequence != peer ||
        message->port != 0x301U || message->priority != 3U ||
        message->payload_len != sizeof(expected) ||
        memcmp(message->payload, expected, sizeof(expected)) != 0) {
        return XLINK_CORRUPT;
    }
    xlink_status_t status = endpoint->id == 2U ? send_data(endpoint) : XLINK_OK;
    endpoint->delivered = status == XLINK_OK;
    return status;
}

static xlink_status_t ingress(void* context, uint32_t previous_hop,
                              const uint8_t* data, size_t size) {
    endpoint_t* endpoint = context;
    if (previous_hop != 3U - endpoint->id) {
        return XLINK_INVALID;
    }
    return xlink_runtime_ingress(endpoint->runtime, 0, previous_hop, data,
                                 size);
}

static int wire_exchange(xlink_shm_t* tx, xlink_shm_t* rx, uint16_t id) {
    uint16_t peer = (uint16_t)(3U - id);
    endpoint_t endpoint = {.id = id};
    const xlink_node_config_t node = {.id = id,
                                      .session = 100U + id,
                                      .receive = accept_data,
                                      .context = &endpoint};
    const xlink_queue_class_t queue = {.packet_size = MTU, .count = 2};
    const xlink_interface_t iface = {
        .id = 0, .max_packet = MTU, .transmit = xlink_shm_send, .context = tx};
    const xlink_route_t route = {
        .first = peer, .last = peer, .interface_id = 0, .next_hop = peer};
    const xlink_runtime_config_t config = {.nodes = &node,
                                           .node_count = 1,
                                           .interfaces = &iface,
                                           .interface_count = 1,
                                           .routes = &route,
                                           .route_count = 1,
                                           .queues = &queue,
                                           .queue_class_count = 1};
    _Alignas(max_align_t) uint8_t workspace[2048];
    CHECK(xlink_runtime_init(&config, workspace, sizeof(workspace),
                             &endpoint.runtime) == XLINK_OK);
    if (id == 1U) {
        CHECK(send_data(&endpoint) == XLINK_OK);
    }
    time_t deadline = seconds() + 8;
    xlink_runtime_stats_t stats = {0};
    while ((!endpoint.delivered || stats.transmitted == 0U) &&
           seconds() < deadline) {
        size_t processed;
        CHECK(xlink_shm_receive(rx, 1, ingress, &endpoint, &processed) ==
              XLINK_OK);
        CHECK(xlink_runtime_poll(endpoint.runtime, 0, 2, &processed) ==
              XLINK_OK);
        CHECK(xlink_runtime_stats(endpoint.runtime, &stats) == XLINK_OK);
        if (processed == 0U) {
            sched_yield();
        }
    }
    CHECK(endpoint.delivered && stats.transmitted == 1U &&
          stats.delivered == 1U);
    CHECK(xlink_runtime_destroy(endpoint.runtime) == XLINK_OK);
    return 0;
}

static int echo_child(int fd, uint8_t* inherited, size_t page) {
    uint8_t* view =
        mmap(NULL, 2U * page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(view != MAP_FAILED && view != inherited);
    CHECK(munmap(inherited, 2U * page) == 0 && close(fd) == 0);
    xlink_shm_t input, reply;
    CHECK(xlink_shm_attach(&input, view, page, 1, XLINK_SHM_CONSUMER) ==
          XLINK_OK);
    CHECK(xlink_shm_attach(&reply, view + page, page, 1, XLINK_SHM_PRODUCER) ==
          XLINK_OK);
    delivery_t state = {.reply = &reply, .busy_once = true};
    size_t processed;
    CHECK(xlink_shm_receive(&input, 2, receive, &state, &processed) ==
              XLINK_BUSY &&
          processed == 0U);
    time_t deadline = seconds() + 8;
    while (state.count < PACKETS && seconds() < deadline) {
        size_t remaining = PACKETS - state.count;
        xlink_status_t status =
            xlink_shm_receive(&input, remaining < SLOTS ? remaining : SLOTS,
                              receive, &state, &processed);
        CHECK(status == XLINK_OK || status == XLINK_BUSY);
        if (processed == 0U) {
            sched_yield();
        }
    }
    CHECK(state.count == PACKETS && wire_exchange(&reply, &input, 2) == 0);
    CHECK(munmap(view, 2U * page) == 0);
    return 0;
}

static int process_exchange(void) {
    size_t bytes, alignment;
    CHECK(xlink_shm_requirements(SLOTS, MTU, &bytes, &alignment) == XLINK_OK);
    long page_size = sysconf(_SC_PAGESIZE);
    CHECK(page_size > 0 && (size_t)page_size >= bytes &&
          (size_t)page_size % alignment == 0U);
    size_t page = (size_t)page_size;
    char path[] = "/tmp/xlink-shm-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0 && unlink(path) == 0 &&
          ftruncate(fd, (off_t)(2U * page)) == 0);
    uint8_t* view =
        mmap(NULL, 2U * page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(view != MAP_FAILED);
    CHECK(xlink_shm_format(view, page, SLOTS, MTU) == XLINK_OK);
    CHECK(xlink_shm_format(view + page, page, SLOTS, MTU) == XLINK_OK);
    xlink_shm_t output, reply;
    CHECK(xlink_shm_attach(&output, view, page, 2, XLINK_SHM_PRODUCER) ==
          XLINK_OK);
    CHECK(xlink_shm_attach(&reply, view + page, page, 2, XLINK_SHM_CONSUMER) ==
          XLINK_OK);
    uint8_t packet[PAYLOAD_BYTES];
    unsigned sent = 0U;
    while (sent < SLOTS) {
        payload(sent, packet);
        CHECK(xlink_shm_send(&output, 2, packet, sizeof(packet), 0) ==
              XLINK_OK);
        ++sent;
    }
    CHECK(xlink_shm_send(&output, 2, packet, sizeof(packet), 0) == XLINK_BUSY);
    memset(packet, 0, sizeof(packet));
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        _Exit(echo_child(fd, view, page));
    }
    CHECK(close(fd) == 0);
    delivery_t state = {0};
    time_t deadline = seconds() + 8;
    bool ok = true;
    while (ok && state.count < PACKETS && seconds() < deadline) {
        if (sent < PACKETS) {
            payload(sent, packet);
            xlink_status_t status =
                xlink_shm_send(&output, 2, packet, sizeof(packet), 0);
            if (status == XLINK_OK) {
                ++sent;
            } else if (status != XLINK_BUSY) {
                ok = false;
            }
        }
        size_t processed;
        ok = ok && xlink_shm_receive(&reply, SLOTS, receive, &state,
                                     &processed) == XLINK_OK;
        if (ok && processed == 0U) {
            sched_yield();
        }
    }
    ok = ok && state.count == PACKETS && wire_exchange(&output, &reply, 1) == 0;
    if (!ok) {
        (void)kill(child, SIGTERM);
    }
    int result;
    CHECK(waitpid(child, &result, 0) == child);
    CHECK(ok && state.count == PACKETS && sent == PACKETS &&
          WIFEXITED(result) && WEXITSTATUS(result) == 0 &&
          munmap(view, 2U * page) == 0);
    return 0;
}

typedef struct {
    xlink_shm_t* input;
    uint8_t value;
    bool retry;
    bool reject;
} slot_probe_t;

static xlink_status_t inspect_slot(void* context, uint32_t neighbor,
                                   const uint8_t* packet, size_t size) {
    slot_probe_t* probe = context;
    size_t retired = 3U;
    if (xlink_shm_receive(probe->input, 1, inspect_slot, context, &retired) !=
            XLINK_BUSY ||
        retired != 0U || neighbor != 9 || size != 1U ||
        packet[0] != probe->value) {
        return XLINK_INVALID;
    }
    if (probe->retry) {
        return XLINK_BUSY;
    }
    return probe->reject ? XLINK_DENIED : XLINK_OK;
}

static int single_slot(void) {
    _Alignas(max_align_t) uint8_t storage[128] = {0};
    size_t bytes = 0, alignment = 0;
    CHECK(xlink_shm_requirements(0, 1, &bytes, &alignment) == XLINK_INVALID);
    CHECK(xlink_shm_requirements(1, 0, &bytes, &alignment) == XLINK_INVALID);
    CHECK(xlink_shm_requirements(UINT32_MAX, 1, &bytes, &alignment) ==
          XLINK_INVALID);
    CHECK(xlink_shm_requirements(1, 1, &bytes, &alignment) == XLINK_OK &&
          bytes < sizeof(storage) && alignment <= _Alignof(max_align_t));
    if (alignment > 1U) {
        CHECK(xlink_shm_format(storage + 1, sizeof(storage) - 1U, 1, 1) ==
              XLINK_INVALID);
    }
    CHECK(xlink_shm_format(storage, bytes - 1U, 1, 1) == XLINK_NO_SPACE);
    xlink_shm_t tx, rx;
    CHECK(xlink_shm_attach(&tx, storage, bytes, 7, XLINK_SHM_PRODUCER) ==
          XLINK_CORRUPT);
    CHECK(xlink_shm_format(storage, bytes, 1, 1) == XLINK_OK);
    CHECK(xlink_shm_attach(&tx, storage, bytes - 1U, 7, XLINK_SHM_PRODUCER) ==
          XLINK_NO_SPACE);
    CHECK(xlink_shm_attach(&tx, storage, bytes, 7, XLINK_SHM_PRODUCER) ==
          XLINK_OK);
    CHECK(xlink_shm_attach(&rx, storage, bytes, 9, XLINK_SHM_CONSUMER) ==
          XLINK_OK);
    uint8_t data[2] = {33U, 66U};
    slot_probe_t probe = {.input = &rx, .value = 33U, .retry = true};
    CHECK(xlink_shm_send(&rx, 7, data, 1, 4) == XLINK_INVALID);
    CHECK(xlink_shm_send(&tx, 2, data, 1, 4) == XLINK_NOT_FOUND);
    CHECK(xlink_shm_send(&tx, 7, data, 2, 4) == XLINK_NO_SPACE);
    CHECK(xlink_shm_send(&tx, 7, data, 1, 8) == XLINK_INVALID);
    CHECK(xlink_shm_send(&tx, 7, data, 1, 4) == XLINK_OK);
    data[0] = 88U;
    size_t processed = 7U;
    CHECK(xlink_shm_receive(&rx, 0, inspect_slot, &probe, &processed) ==
              XLINK_OK &&
          processed == 0U);
    CHECK(xlink_shm_receive(&rx, 3, inspect_slot, &probe, &processed) ==
              XLINK_BUSY &&
          processed == 0U);
    CHECK(xlink_shm_send(&tx, 7, data, 1, 1) == XLINK_BUSY);
    probe.retry = false;
    probe.reject = true;
    CHECK(xlink_shm_receive(&rx, 3, inspect_slot, &probe, &processed) ==
              XLINK_DENIED &&
          processed == 1U);
    CHECK(xlink_shm_send(&tx, 7, data, 1, 1) == XLINK_OK);
    probe.reject = false;
    probe.value = 88U;
    CHECK(xlink_shm_receive(&rx, 3, inspect_slot, &probe, &processed) ==
              XLINK_OK &&
          processed == 1U);
    CHECK(xlink_shm_receive(&rx, 3, inspect_slot, &probe, &processed) ==
              XLINK_OK &&
          processed == 0U);
    return 0;
}

int main(void) {
    CHECK(single_slot() == 0);
    return process_exchange();
}
