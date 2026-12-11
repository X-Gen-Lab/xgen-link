/**
 * \file            fabric_ipc_threads.c
 * \brief           Concurrent producers and pinned latest-value delivery
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/fabric/ipc.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%d: %s\n", __LINE__, #condition);                 \
            abort();                                                           \
        }                                                                      \
    } while (0)

enum { PER_PRODUCER = 4000, PRODUCERS = 2, MAX_IDLE = 1000000 };

static const xlink_fabric_domain_identity_t source = {
    .boot_incarnation = 1, .generation = 1, .device_id = 1, .domain_id = 1};
static const xlink_fabric_domain_identity_t target = {
    .boot_incarnation = 1, .generation = 1, .device_id = 1, .domain_id = 2};

typedef struct {
    uint16_t origin;
    uint16_t sequence;
} sample_t;

typedef struct {
    xlink_fabric_ipc_sender_t sender;
    uint16_t origin;
} producer_t;

typedef struct {
    xlink_fabric_ipc_receiver_t receiver;
    pthread_barrier_t claimed;
    pthread_barrier_t observed;
} consumer_t;

static void wait_at(pthread_barrier_t* barrier) {
    int status = pthread_barrier_wait(barrier);
    CHECK(status == 0 || status == PTHREAD_BARRIER_SERIAL_THREAD);
}

static bool try_enter(void* context) {
    return pthread_mutex_trylock(context) == 0;
}

static void leave(void* context) {
    CHECK(pthread_mutex_unlock(context) == 0);
}

static void* produce(void* context) {
    producer_t* producer = context;
    for (uint16_t sequence = 0; sequence < PER_PRODUCER; ++sequence) {
        const sample_t sample = {producer->origin, sequence};
        const xlink_record_t record = {(const uint8_t*)&sample, sizeof(sample),
                                       1, 200};
        xlink_status_t status;
        unsigned idle = 0;
        while ((status = xlink_fabric_ipc_submit(&producer->sender, &record,
                                                 20)) == XLINK_BUSY) {
            CHECK(++idle < MAX_IDLE);
            sched_yield();
        }
        CHECK(status == XLINK_OK);
    }
    return NULL;
}

static xlink_status_t consume(void* context, const xlink_record_t* record) {
    uint16_t* next = context;
    CHECK(record->size == sizeof(sample_t) && record->first_us == 1 &&
          record->deadline_us == 200);
    sample_t sample;
    memcpy(&sample, record->data, sizeof(sample));
    CHECK(sample.origin < PRODUCERS && sample.sequence == next[sample.origin]);
    ++next[sample.origin];
    return XLINK_OK;
}

static xlink_status_t fence(void* context, uint64_t generation) {
    (void)context;
    return generation == 9 ? XLINK_OK : XLINK_DENIED;
}

static void mediated_fifo(void) {
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    xlink_fabric_ipc_t channel = {0};
    xlink_fabric_ipc_slot_t slots[5];
    uint8_t payload[5 * sizeof(sample_t)];
    const xlink_fabric_ipc_config_t config = {
        .source = source,
        .target = target,
        .sync = {try_enter, leave, &mutex},
        .slots = slots,
        .payload = payload,
        .payload_bytes = sizeof(payload),
        .generation = 9,
        .capacity = 5,
        .max_record = sizeof(sample_t),
        .mode = XLINK_FABRIC_FIFO};
    xlink_fabric_ipc_receiver_t receiver = {.channel = &channel,
                                            .generation = 9,
                                            .source = source,
                                            .target = target};
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_OK);
    producer_t producers[PRODUCERS];
    pthread_t threads[PRODUCERS];
    for (uint16_t index = 0; index < PRODUCERS; ++index) {
        producers[index] = (producer_t){.sender = {&channel, 9, source, target},
                                        .origin = index};
        CHECK(pthread_create(&threads[index], NULL, produce,
                             &producers[index]) == 0);
    }

    uint16_t next[PRODUCERS] = {0};
    unsigned received = 0;
    unsigned idle = 0;
    while (received < PER_PRODUCER * PRODUCERS) {
        xlink_status_t status =
            xlink_fabric_ipc_rx_step(&receiver, 21, consume, next);
        if (status == XLINK_OK) {
            ++received;
            idle = 0;
        } else {
            CHECK(status == XLINK_BUSY || status == XLINK_NOT_FOUND);
            CHECK(++idle < MAX_IDLE);
            sched_yield();
        }
    }
    for (uint16_t index = 0; index < PRODUCERS; ++index) {
        CHECK(pthread_join(threads[index], NULL) == 0);
        CHECK(next[index] == PER_PRODUCER);
    }
    CHECK(xlink_fabric_ipc_rx_step(&receiver, 21, consume, next) ==
          XLINK_NOT_FOUND);
    CHECK(xlink_fabric_ipc_quiesce(&channel, 9) == XLINK_OK);
    CHECK(xlink_fabric_ipc_retire(&channel, 9, false, fence, NULL) == XLINK_OK);
    CHECK(pthread_mutex_destroy(&mutex) == 0);
}

static xlink_status_t verify_pinned(void* context,
                                    const xlink_record_t* record) {
    consumer_t* consumer = context;
    CHECK(record->size == 1 && record->data[0] == 37);
    wait_at(&consumer->claimed);
    wait_at(&consumer->observed);
    CHECK(record->data[0] == 37);
    return XLINK_OK;
}

static void* consume_latest(void* context) {
    consumer_t* consumer = context;
    CHECK(xlink_fabric_ipc_rx_step(&consumer->receiver, 2, verify_pinned,
                                   consumer) == XLINK_OK);
    return NULL;
}

static void pinned_latest(void) {
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    xlink_fabric_ipc_t channel = {0};
    xlink_fabric_ipc_slot_t slot;
    uint8_t payload;
    const xlink_fabric_ipc_config_t config = {
        .source = source,
        .target = target,
        .sync = {try_enter, leave, &mutex},
        .slots = &slot,
        .payload = &payload,
        .payload_bytes = sizeof(payload),
        .generation = 9,
        .capacity = 1,
        .max_record = 1,
        .mode = XLINK_FABRIC_LATEST};
    xlink_fabric_ipc_sender_t sender = {&channel, 9, source, target};
    consumer_t consumer = {.receiver = {.channel = &channel,
                                        .generation = 9,
                                        .source = source,
                                        .target = target}};
    CHECK(pthread_barrier_init(&consumer.claimed, NULL, 2) == 0);
    CHECK(pthread_barrier_init(&consumer.observed, NULL, 2) == 0);
    CHECK(xlink_fabric_ipc_init(&channel, &config) == XLINK_OK);
    uint8_t byte = 37;
    const xlink_record_t record = {&byte, 1, 1, 10};
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 1) == XLINK_OK);
    pthread_t reader;
    CHECK(pthread_create(&reader, NULL, consume_latest, &consumer) == 0);
    wait_at(&consumer.claimed);
    CHECK(pthread_mutex_trylock(&mutex) == 0);
    leave(&mutex);
    byte = 38;
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 2) == XLINK_BUSY);
    wait_at(&consumer.observed);
    CHECK(pthread_join(reader, NULL) == 0);
    CHECK(xlink_fabric_ipc_submit(&sender, &record, 2) == XLINK_OK);
    CHECK(xlink_fabric_ipc_quiesce(&channel, 9) == XLINK_OK);
    CHECK(xlink_fabric_ipc_retire(&channel, 9, true, fence, NULL) == XLINK_OK);
    CHECK(pthread_barrier_destroy(&consumer.claimed) == 0);
    CHECK(pthread_barrier_destroy(&consumer.observed) == 0);
    CHECK(pthread_mutex_destroy(&mutex) == 0);
}

int main(void) {
    mediated_fifo();
    pinned_latest();
    return 0;
}
