/**
 * \file            test_kernel.c
 * \brief           Exercise local flow delivery and node ownership
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/runtime/kernel.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);         \
            abort();                                                           \
        }                                                                      \
    } while (0)

/* The golden sample has independent logical and byte-level expectations from
 * M1. Primary and sibling nodes intentionally use the same endpoint numbers. */
enum {
    DOMAIN = 1,
    SOURCE = 0x0101,
    TARGET = 0x0102,
    SIBLING = 0x0103,
    SOURCE_ENDPOINT = 0x40,
    TARGET_ENDPOINT = 0x41
};

static const uint8_t velocity[] = {0x85, 0xff, 0x2d, 0x00};

typedef enum { MOTION, HEARTBEAT, REQUEST, RESPONSE, EMPTY, FLOW_COUNT } path_t;

enum { NODE_COUNT = 3, MAX_DATA = 4 };

typedef struct {
    uint32_t flow;
    uint32_t sequence;
    uint64_t source_generation;
    uint64_t target_generation;
    uint64_t expiry;
    xlink_kernel_rpc_t rpc;
    uint16_t size;
    uint8_t data[MAX_DATA];
    bool has_time;
    bool has_rpc;
} observation_t;

typedef struct fixture fixture_t;
typedef void (*inspect_fn)(fixture_t* fixture, const xlink_kernel_flow_t* flow,
                           const xlink_kernel_message_t* message);

struct fixture {
    xlink_kernel_t kernel;
    xlink_kernel_config_t config;
    xlink_kernel_flow_t flows[FLOW_COUNT];
    xlink_kernel_node_t nodes[NODE_COUNT];
    xlink_kernel_slot_t slots[FLOW_COUNT];
    uint8_t blocks[FLOW_COUNT][MAX_DATA];
    xlink_kernel_rpc_t rpc_records[2];
    uint64_t deadlines[FLOW_COUNT];
    uint64_t now;
    unsigned clock_reads;
    unsigned depth;
    unsigned calls;
    observation_t seen[16];
    inspect_fn inspect;
    uint16_t retiring;
    const xlink_kernel_message_t* pending_request;
    fixture_t* peer;
};

static uint64_t generation(uint16_t id) {
    switch (id) {
        case SOURCE:
            return 7;
        case TARGET:
            return 9;
        case SIBLING:
            return UINT64_C(0x100000003);
        default:
            abort();
    }
}

static uint64_t clock_us(void* context) {
    fixture_t* f = context;
    ++f->clock_reads;
    return f->now;
}

static void receive(void* context, const xlink_kernel_flow_t* flow,
                    const xlink_kernel_message_t* message) {
    fixture_t* f = context;
    CHECK(f->depth == 0);
    ++f->depth;
    CHECK(f->calls < sizeof(f->seen) / sizeof(f->seen[0]));
    observation_t* event = &f->seen[f->calls++];
    event->flow = flow->id;
    event->source_generation = message->source_generation;
    event->target_generation = message->target_generation;
    event->sequence = message->sequence;
    event->size = message->size;
    CHECK(event->size == flow->size && event->size <= sizeof(event->data));
    if (event->size) {
        CHECK(message->data);
        memcpy(event->data, message->data, event->size);
    }
    if (message->rpc) {
        event->has_rpc = true;
        event->rpc = *message->rpc;
    }
    if (message->expires_us) {
        event->has_time = true;
        event->expiry = *message->expires_us;
    }
    if (f->inspect) {
        inspect_fn inspect = f->inspect;
        f->inspect = NULL;
        inspect(f, flow, message);
    }
    --f->depth;
}

static void configure(fixture_t* f) {
    *f = (fixture_t){0};
    f->nodes[0].id = SOURCE;
    f->nodes[1].id = TARGET;
    f->nodes[2].id = SIBLING;
    f->flows[MOTION] =
        (xlink_kernel_flow_t){.source = SOURCE,
                              .source_endpoint = SOURCE_ENDPOINT,
                              .destination = TARGET,
                              .destination_endpoint = TARGET_ENDPOINT,
                              .kind = XLINK_KERNEL_SAMPLE,
                              .traffic_class = XLINK_KERNEL_REALTIME,
                              .schema = 1,
                              .size = 4,
                              .window = 1024,
                              .timed = true};
    f->flows[HEARTBEAT] = f->flows[MOTION];
    f->flows[HEARTBEAT].source = SIBLING;
    f->flows[REQUEST] =
        (xlink_kernel_flow_t){.source = SOURCE,
                              .source_endpoint = 0x50,
                              .destination = TARGET,
                              .destination_endpoint = 0x51,
                              .kind = XLINK_KERNEL_REQUEST,
                              .traffic_class = XLINK_KERNEL_TRANSACTIONAL,
                              .schema = 2,
                              .size = 2,
                              .timed = true};
    f->flows[RESPONSE] = f->flows[REQUEST];
    f->flows[RESPONSE].source = TARGET;
    f->flows[RESPONSE].source_endpoint = 0x51;
    f->flows[RESPONSE].destination = SOURCE;
    f->flows[RESPONSE].destination_endpoint = 0x50;
    f->flows[RESPONSE].kind = XLINK_KERNEL_RESPONSE;
    f->flows[EMPTY] = (xlink_kernel_flow_t){.source = SIBLING,
                                            .source_endpoint = 0x60,
                                            .destination = SIBLING,
                                            .destination_endpoint = 0x61,
                                            .kind = XLINK_KERNEL_SAMPLE,
                                            .schema = 3,
                                            .window = 4};
    for (size_t i = 0; i < FLOW_COUNT; ++i) {
        f->flows[i].id = 70001U + (uint32_t)i;
        f->flows[i].receive = receive;
        f->flows[i].context = f;
        f->slots[i].capacity = f->flows[i].size;
        if (f->flows[i].size) {
            f->slots[i].data = f->blocks[i];
        }
        if (f->flows[i].timed) {
            f->slots[i].expires_us = &f->deadlines[i];
        }
    }
    f->slots[REQUEST].rpc = &f->rpc_records[0];
    f->slots[RESPONSE].rpc = &f->rpc_records[1];
    f->config = (xlink_kernel_config_t){.domain = DOMAIN,
                                        .nodes = f->nodes,
                                        .node_count = NODE_COUNT,
                                        .flows = f->flows,
                                        .slots = f->slots,
                                        .flow_count = FLOW_COUNT,
                                        .now = clock_us,
                                        .clock_context = f};
}

static void activate(fixture_t* f) {
    CHECK(xlink_kernel_init(&f->kernel, &f->config) == XLINK_OK);
    for (size_t i = 0; i < NODE_COUNT; ++i) {
        uint16_t id = f->nodes[i].id;
        CHECK(xlink_kernel_state(&f->kernel, id) == XLINK_KERNEL_UNBOUND);
        CHECK(xlink_kernel_bind(&f->kernel, id, generation(id)) == XLINK_OK);
    }
    CHECK(!xlink_kernel_ready(&f->kernel));
}

static void setup(fixture_t* f) {
    configure(f);
    activate(f);
}

static xlink_kernel_message_t make_message(const fixture_t* f, path_t path,
                                           const uint8_t* data, uint16_t size,
                                           const uint64_t* expiry) {
    const xlink_kernel_flow_t* flow = &f->flows[path];
    return (xlink_kernel_message_t){
        .source_generation = generation(flow->source),
        .target_generation = generation(flow->destination),
        .data = data,
        .size = size,
        .expires_us = expiry};
}

static xlink_status_t submit(fixture_t* f, path_t path,
                             const xlink_kernel_message_t* message) {
    return xlink_kernel_submit(&f->kernel, f->flows[path].id, message);
}

static xlink_status_t sample(fixture_t* f, path_t path, uint32_t sequence,
                             const uint8_t* bytes, uint16_t size, uint64_t now,
                             uint64_t expiry) {
    f->now = now;
    xlink_kernel_message_t message = make_message(
        f, path, bytes, size, f->flows[path].timed ? &expiry : NULL);
    message.sequence = sequence;
    return submit(f, path, &message);
}

static size_t run(fixture_t* f, uint64_t now, size_t budget) {
    size_t worked = SIZE_MAX;
    f->now = now;
    CHECK(xlink_kernel_step(&f->kernel, budget, &worked) == XLINK_OK);
    CHECK(worked <= budget);
    return worked;
}

static void run_until_idle(fixture_t* f) {
    size_t transitions = 0;
    while (xlink_kernel_ready(&f->kernel)) {
        CHECK(++transitions <= FLOW_COUNT + NODE_COUNT);
        CHECK(run(f, f->now, 1) == 1);
    }
}

static void sample_copy_and_order(void) {
    fixture_t f;
    setup(&f);
    uint8_t data[4];
    memcpy(data, velocity, sizeof(data));
    CHECK(sample(&f, MOTION, UINT32_MAX - 1, data, sizeof(data), 0, 10) ==
          XLINK_OK);
    memset(data, 0, sizeof(data));
    CHECK(f.calls == 0);
    CHECK(run(&f, 1, 0) == 0 && f.calls == 0);
    CHECK(run(&f, 1, 1) == 1 && f.calls == 1);
    CHECK(f.seen[0].sequence == UINT32_MAX - 1);
    CHECK(memcmp(f.seen[0].data, velocity, 4) == 0);

    CHECK(sample(&f, MOTION, UINT32_MAX, velocity, 4, 2, 10) == XLINK_OK);
    CHECK(sample(&f, MOTION, 0, data, 4, 3, 10) == XLINK_OK);
    CHECK(sample(&f, MOTION, 0, velocity, 4, 3, 10) == XLINK_DUPLICATE);
    CHECK(sample(&f, MOTION, UINT32_C(0x80000000), velocity, 4, 3, 10) ==
          XLINK_DENIED);
    CHECK(sample(&f, MOTION, UINT32_MAX, velocity, 4, 3, 10) == XLINK_DENIED);
    CHECK(sample(&f, MOTION, 1, velocity, 4, 4, 4) == XLINK_TIMEOUT);
    CHECK(sample(&f, MOTION, 1, NULL, 4, 4, 10) != XLINK_OK);
    CHECK(sample(&f, MOTION, 1, velocity, 3, 4, 10) != XLINK_OK);
    const uint8_t oversized[5] = {1, 2, 3, 4, 5};
    CHECK(sample(&f, MOTION, 1, oversized, 5, 4, 10) != XLINK_OK);
    CHECK(run(&f, 4, 1) == 1 && f.calls == 2);
    CHECK(f.seen[1].sequence == 0);
    CHECK(memcmp(f.seen[1].data, data, sizeof(data)) == 0);

    CHECK(sample(&f, MOTION, 1, velocity, 4, 5, 6) == XLINK_OK);
    CHECK(run(&f, 6, 1) == 1 && f.calls == 2);
    CHECK(run(&f, 7, 1) == 0 && f.calls == 2);
}

static void rpc_during_receive(fixture_t* f, const xlink_kernel_flow_t* flow,
                               const xlink_kernel_message_t* request) {
    CHECK(flow->id == f->flows[REQUEST].id && request->rpc);
    size_t nested = SIZE_MAX;
    CHECK(xlink_kernel_step(&f->kernel, 32, &nested) == XLINK_BUSY);
    CHECK(nested == 0 && f->calls == 1);
    CHECK(submit(f, REQUEST, request) == XLINK_BUSY);
    uint8_t value[2] = {0xcd, 0xab};
    uint64_t deadline = *request->expires_us;
    xlink_kernel_rpc_t identity = {
        .message_id = UINT64_C(0x200000088),
        .requester_generation = request->source_generation,
        .transaction_id = request->rpc->transaction_id};
    xlink_kernel_message_t response =
        make_message(f, RESPONSE, value, 2, &deadline);
    response.rpc = &identity;
    CHECK(submit(f, RESPONSE, &response) == XLINK_OK);
    CHECK(f->calls == 1);
    value[0] = 0;
    identity.transaction_id = UINT64_MAX;
    deadline = 0;
}

static void rpc_copy_and_reentry(void) {
    fixture_t f;
    setup(&f);
    uint64_t deadline = 100;
    uint8_t query[2] = {0x34, 0x12};
    xlink_kernel_rpc_t id = {.message_id = 0,
                             .transaction_id = 0,
                             .requester_generation = generation(SOURCE)};
    xlink_kernel_message_t request =
        make_message(&f, REQUEST, query, 2, &deadline);
    request.rpc = &id;
    CHECK(submit(&f, REQUEST, &request) == XLINK_OK);
    CHECK(submit(&f, REQUEST, &request) == XLINK_BUSY);
    id.message_id = UINT64_MAX;
    id.transaction_id = UINT64_MAX;
    id.requester_generation = 0;
    deadline = 0;
    query[0] = 0;
    f.inspect = rpc_during_receive;
    CHECK(run(&f, 90, 1) == 1 && f.calls == 1);
    CHECK(xlink_kernel_ready(&f.kernel));
    CHECK(run(&f, 91, 3) == 1 && f.calls == 2);
    CHECK(!xlink_kernel_ready(&f.kernel));
    const observation_t* a = &f.seen[0];
    const observation_t* b = &f.seen[1];
    CHECK(a->flow == f.flows[REQUEST].id && b->flow == f.flows[RESPONSE].id);
    CHECK(a->has_rpc && b->has_rpc && a->has_time && b->has_time);
    CHECK(a->size == 2 && a->data[0] == 0x34 && a->data[1] == 0x12);
    CHECK(b->size == 2 && b->data[0] == 0xcd && b->data[1] == 0xab);
    CHECK(a->source_generation == b->target_generation &&
          a->target_generation == b->source_generation);
    CHECK(a->rpc.requester_generation == generation(SOURCE) &&
          b->rpc.requester_generation == a->rpc.requester_generation);
    CHECK(a->rpc.message_id == 0 && b->rpc.message_id == UINT64_C(0x200000088));
    CHECK(a->rpc.transaction_id == b->rpc.transaction_id &&
          b->rpc.transaction_id == 0 && b->rpc.outcome == 0);
    CHECK(a->expiry == 100 && b->expiry == 100);
}

static void typed_admission_and_clock(void) {
    fixture_t f;
    setup(&f);
    uint64_t expires = UINT64_MAX;
    xlink_kernel_rpc_t id = {.message_id = UINT64_MAX,
                             .transaction_id = UINT64_MAX,
                             .requester_generation = generation(TARGET)};
    xlink_kernel_message_t message =
        make_message(&f, RESPONSE, velocity, 2, &expires);
    message.rpc = &id;
    CHECK(submit(&f, RESPONSE, &message) != XLINK_OK);
    id.requester_generation = generation(SOURCE);
    id.outcome = 2;
    CHECK(submit(&f, RESPONSE, &message) != XLINK_OK);
    id.outcome = 0;
    message.sequence = 1;
    CHECK(submit(&f, RESPONSE, &message) != XLINK_OK);
    message.sequence = 0;
    message.rpc = NULL;
    CHECK(submit(&f, RESPONSE, &message) != XLINK_OK);
    message.rpc = &id;
    message.expires_us = NULL;
    CHECK(submit(&f, RESPONSE, &message) != XLINK_OK);
    message.expires_us = &expires;
    f.now = UINT64_MAX - 1;
    CHECK(submit(&f, RESPONSE, &message) == XLINK_OK);
    CHECK(run(&f, f.now, 1) == 1 && f.calls == 1);
    CHECK(f.seen[0].rpc.message_id == UINT64_MAX);
    CHECK(f.seen[0].rpc.transaction_id == UINT64_MAX);
    id.message_id--;
    id.transaction_id--;
    CHECK(submit(&f, RESPONSE, &message) == XLINK_OK);
    CHECK(run(&f, UINT64_MAX, 1) == 1 && f.calls == 1);
    CHECK(submit(&f, RESPONSE, &message) == XLINK_TIMEOUT);

    message = make_message(&f, EMPTY, NULL, 0, &expires);
    CHECK(submit(&f, EMPTY, &message) != XLINK_OK);
    message.expires_us = NULL;
    message.rpc = &id;
    CHECK(submit(&f, EMPTY, &message) != XLINK_OK);
    message.rpc = NULL;
    CHECK(xlink_kernel_submit(&f.kernel, 0xdeadbeefU, &message) ==
          XLINK_NOT_FOUND);
    unsigned reads = f.clock_reads;
    CHECK(submit(&f, EMPTY, &message) == XLINK_OK);
    CHECK(xlink_kernel_ready(&f.kernel));
    CHECK(run(&f, UINT64_MAX, 0) == 0 && f.calls == 1);
    CHECK(run(&f, UINT64_MAX, 1) == 1 && f.calls == 2);
    CHECK(f.clock_reads == reads);
    CHECK(!f.seen[1].has_time && !f.seen[1].has_rpc && f.seen[1].size == 0);
}

static void clock_advances_in_callback(fixture_t* f,
                                       const xlink_kernel_flow_t* flow,
                                       const xlink_kernel_message_t* message) {
    (void)flow;
    CHECK(message->expires_us && *message->expires_us == 20);
    f->now = 20;
}

static void time_checked_at_each_delivery(void) {
    fixture_t f;
    setup(&f);
    CHECK(sample(&f, MOTION, 1, velocity, 4, 10, 20) == XLINK_OK);
    CHECK(sample(&f, HEARTBEAT, 1, velocity, 4, 10, 20) == XLINK_OK);
    f.inspect = clock_advances_in_callback;
    CHECK(run(&f, 19, 2) == 2 && f.calls == 1);
    CHECK(!xlink_kernel_ready(&f.kernel));
}

static void busy_sample_during_callback(fixture_t* f,
                                        const xlink_kernel_flow_t* flow,
                                        const xlink_kernel_message_t* message) {
    CHECK(flow->id == f->flows[MOTION].id);
    CHECK(memcmp(message->data, velocity, 4) == 0 && message->sequence == 1);
    uint8_t replacement[] = {1, 2, 3, 4};
    CHECK(sample(f, MOTION, 2, replacement, 4, f->now, 100) == XLINK_BUSY);
    CHECK(memcmp(message->data, velocity, 4) == 0 && message->sequence == 1);
}

static void quota_and_fairness(void) {
    fixture_t f;
    setup(&f);
    CHECK(sample(&f, MOTION, 1, velocity, 4, 0, 100) == XLINK_OK);
    f.inspect = busy_sample_during_callback;
    CHECK(run(&f, 1, 1) == 1 && f.calls == 1);
    CHECK(sample(&f, MOTION, 2, velocity, 4, 1, 100) == XLINK_OK);
    CHECK(sample(&f, HEARTBEAT, 33, velocity, 4, 1, 100) == XLINK_OK);

    bool sibling_served = false;
    for (uint32_t i = 0; i < FLOW_COUNT && !sibling_served; ++i) {
        CHECK(run(&f, i + 2, 1) == 1);
        const observation_t* last = &f.seen[f.calls - 1];
        sibling_served = last->flow == f.flows[HEARTBEAT].id;
        if (sibling_served) {
            CHECK(last->sequence == 33 &&
                  last->source_generation == generation(SIBLING));
        } else {
            CHECK(last->flow == f.flows[MOTION].id);
            CHECK(sample(&f, MOTION, 3 + i, velocity, 4, i + 2, 100) ==
                  XLINK_OK);
        }
    }
    CHECK(sibling_served);
    run_until_idle(&f);
}

static void require_unpublished(fixture_t* f) {
    CHECK(xlink_kernel_init(&f->kernel, &f->config) != XLINK_OK);
    CHECK(xlink_kernel_state(&f->kernel, SOURCE) == XLINK_KERNEL_ABSENT);
    CHECK(!xlink_kernel_ready(&f->kernel));
}

static void empty_runtime(void) {
    xlink_kernel_t runtime = {0};
    const xlink_kernel_config_t config = {.domain = DOMAIN};
    size_t worked = SIZE_MAX;
    CHECK(xlink_kernel_init(&runtime, &config) == XLINK_OK);
    CHECK(!xlink_kernel_ready(&runtime));
    CHECK(xlink_kernel_state(&runtime, SOURCE) == XLINK_KERNEL_ABSENT);
    CHECK(xlink_kernel_step(&runtime, SIZE_MAX, &worked) == XLINK_OK);
    CHECK(worked == 0);
    CHECK(xlink_kernel_deinit(&runtime) == XLINK_OK);
    CHECK(xlink_kernel_init(&runtime, &config) == XLINK_OK);
    CHECK(xlink_kernel_deinit(&runtime) == XLINK_OK);
}

static void binding_rollback(void) {
    fixture_t f;
    configure(&f);
    f.nodes[NODE_COUNT - 1].id = SOURCE;
    require_unpublished(&f);
    f.nodes[NODE_COUNT - 1].id = SIBLING;
    f.flows[EMPTY].id = f.flows[MOTION].id;
    require_unpublished(&f);
    f.flows[EMPTY].id = 70001U + EMPTY;
    f.flows[EMPTY].destination = 999;
    require_unpublished(&f);
    f.flows[EMPTY].destination = SIBLING;
    f.flows[EMPTY].source_endpoint = 0;
    require_unpublished(&f);
    f.flows[EMPTY].source_endpoint = 0x60;
    f.flows[EMPTY].traffic_class = 4;
    require_unpublished(&f);
    f.flows[EMPTY].traffic_class = XLINK_KERNEL_REALTIME;
    f.flows[EMPTY].window = UINT32_C(0x80000000);
    require_unpublished(&f);
    f.flows[EMPTY].window = 0;
    require_unpublished(&f);
    f.flows[EMPTY].window = 4;
    f.flows[EMPTY].schema = 0;
    require_unpublished(&f);
    f.flows[EMPTY].schema = 3;
    f.flows[EMPTY].kind = UINT8_MAX;
    require_unpublished(&f);
    f.flows[EMPTY].kind = XLINK_KERNEL_SAMPLE;
    f.flows[EMPTY].receive = NULL;
    require_unpublished(&f);
    f.flows[EMPTY].receive = receive;
    f.slots[RESPONSE].capacity = 1;
    require_unpublished(&f);
    f.slots[RESPONSE].capacity = 2;
    f.slots[RESPONSE].rpc = NULL;
    require_unpublished(&f);
    f.slots[RESPONSE].rpc = &f.rpc_records[1];
    f.slots[RESPONSE].expires_us = NULL;
    require_unpublished(&f);
    f.slots[RESPONSE].expires_us = &f.deadlines[RESPONSE];
    f.config.now = NULL;
    require_unpublished(&f);
    f.config.now = clock_us;
    uint8_t overlap[8] = {0};
    f.slots[MOTION].data = overlap;
    f.slots[HEARTBEAT].data = overlap + 3;
    require_unpublished(&f);
    f.slots[MOTION].data = f.blocks[MOTION];
    f.slots[HEARTBEAT].data = f.blocks[HEARTBEAT];
    f.slots[RESPONSE].rpc = f.slots[REQUEST].rpc;
    require_unpublished(&f);
    f.slots[RESPONSE].rpc = &f.rpc_records[1];

    CHECK(xlink_kernel_init(&f.kernel, &f.config) == XLINK_OK);
    CHECK(xlink_kernel_bind(&f.kernel, 0x1234, 1) == XLINK_NOT_FOUND);
    CHECK(xlink_kernel_bind(&f.kernel, SOURCE, 0) != XLINK_OK);
    CHECK(xlink_kernel_state(&f.kernel, SOURCE) == XLINK_KERNEL_UNBOUND);
    CHECK(xlink_kernel_bind(&f.kernel, SOURCE, generation(SOURCE)) == XLINK_OK);
    CHECK(xlink_kernel_bind(&f.kernel, SOURCE, generation(SOURCE) + 1) !=
          XLINK_OK);
    CHECK(sample(&f, MOTION, 17, velocity, 4, 0, 10) != XLINK_OK);
    CHECK(!xlink_kernel_ready(&f.kernel));
    CHECK(xlink_kernel_bind(&f.kernel, TARGET, generation(TARGET)) == XLINK_OK);
    CHECK(sample(&f, MOTION, 17, velocity, 4, 0, 10) == XLINK_OK);

    fixture_t other;
    configure(&other);
    CHECK(xlink_kernel_init(&f.kernel, &other.config) != XLINK_OK);
    CHECK(xlink_kernel_deinit(&f.kernel) == XLINK_BUSY);
    CHECK(run(&f, 0, 1) == 1 && f.calls == 1 && other.calls == 0);
    CHECK(f.seen[0].sequence == 17 &&
          f.seen[0].target_generation == generation(TARGET));
}

static void admit_runtime_partition(void) {
    CHECK(xlink_kernel_check_partition(NULL, 0) == XLINK_OK);
    CHECK(xlink_kernel_check_partition(NULL, 1) == XLINK_INVALID);
    const xlink_kernel_config_t* one[] = {NULL};
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_INVALID);
    xlink_kernel_config_t extra = {.domain = DOMAIN, .node_count = 2};
    one[0] = &extra;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_INVALID);
    xlink_kernel_node_t additional[] = {{.id = 0x0201}, {.id = 0x0202}};
    extra.nodes = additional;
    extra.domain = 0;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_INVALID);
    extra.domain = DOMAIN;
    additional[1].id = 0;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_INVALID);
    additional[1].id = additional[0].id;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_DUPLICATE);
    additional[1].id = 0x0202;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_OK);
    xlink_kernel_flow_t unused_flow = {0};
    xlink_kernel_slot_t unused_slot = {0};
    extra.flow_count = 1;
    extra.flows = &unused_flow;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_INVALID);
    extra.flows = NULL;
    extra.slots = &unused_slot;
    CHECK(xlink_kernel_check_partition(one, 1) == XLINK_INVALID);
    extra.slots = NULL;
    extra.flow_count = 0;

    fixture_t installed;
    fixture_t candidate;
    configure(&installed);
    configure(&candidate);
    const xlink_kernel_config_t* owners[] = {&extra, &installed.config,
                                             &candidate.config};
    CHECK(xlink_kernel_check_partition(owners, 2) == XLINK_OK);
    activate(&installed);
    CHECK(sample(&installed, MOTION, 3, velocity, 4, 0, 10) == XLINK_OK);
    CHECK(xlink_kernel_check_partition(owners, 3) == XLINK_DUPLICATE);
    CHECK(xlink_kernel_state(&candidate.kernel, SOURCE) == XLINK_KERNEL_ABSENT);
    CHECK(xlink_kernel_state(&installed.kernel, SOURCE) == XLINK_KERNEL_ACTIVE);
    CHECK(xlink_kernel_ready(&installed.kernel) && installed.calls == 0);

    candidate.config.domain = DOMAIN + 1;
    CHECK(xlink_kernel_check_partition(owners, 3) == XLINK_OK);
    activate(&candidate);
    CHECK(sample(&candidate, MOTION, 3, velocity, 4, 0, 10) == XLINK_OK);
    CHECK(run(&installed, 1, 1) == 1 && installed.calls == 1);
    CHECK(run(&candidate, 2, 1) == 1 && candidate.calls == 1);
    CHECK(installed.seen[0].sequence == 3 && candidate.seen[0].sequence == 3);
}

static void close_inside_callback(fixture_t* f, const xlink_kernel_flow_t* flow,
                                  const xlink_kernel_message_t* message) {
    CHECK(flow->id == f->flows[MOTION].id);
    CHECK(submit(f, REQUEST, f->pending_request) == XLINK_OK);
    CHECK(sample(f, EMPTY, 99, NULL, 0, f->now, 0) == XLINK_OK);
    uint16_t node = f->retiring;
    uint64_t gen = generation(node);
    CHECK(xlink_kernel_quiesce(&f->kernel, node, gen) == XLINK_OK);
    CHECK(xlink_kernel_state(&f->kernel, node) == XLINK_KERNEL_QUIESCING);
    CHECK(xlink_kernel_quiesce(&f->kernel, node, gen) == XLINK_OK);
    CHECK(xlink_kernel_unbind(&f->kernel, node, gen) == XLINK_BUSY);
    CHECK(xlink_kernel_bind(&f->kernel, node, gen + 1) != XLINK_OK);
    size_t worked = 99;
    CHECK(xlink_kernel_step(&f->kernel, 1, &worked) == XLINK_BUSY &&
          worked == 0);
    CHECK(xlink_kernel_deinit(&f->kernel) == XLINK_BUSY);
    CHECK(sample(f, MOTION, 41, velocity, 4, 1, 10) != XLINK_OK);
    CHECK(f->calls == 1 && f->depth == 1);
    CHECK(message->sequence == 40 && memcmp(message->data, velocity, 4) == 0);
}

static void retire_one_endpoint(uint16_t node) {
    fixture_t f;
    setup(&f);
    f.retiring = node;
    uint64_t gen = generation(node);
    uint64_t deadline = 100;
    xlink_kernel_message_t req =
        make_message(&f, REQUEST, velocity, 2, &deadline);
    xlink_kernel_rpc_t id = {.message_id = 8,
                             .requester_generation = generation(SOURCE),
                             .transaction_id = 17};
    req.rpc = &id;
    CHECK(sample(&f, MOTION, 40, velocity, 4, 0, 10) == XLINK_OK);
    f.pending_request = &req;
    f.inspect = close_inside_callback;
    CHECK(run(&f, 1, 1) == 1 && f.calls == 1);
    CHECK(xlink_kernel_state(&f.kernel, node) == XLINK_KERNEL_QUIESCING);
    CHECK(run(&f, 1, 0) == 0);
    CHECK(xlink_kernel_state(&f.kernel, node) == XLINK_KERNEL_QUIESCING);
    CHECK(xlink_kernel_unbind(&f.kernel, node, gen) == XLINK_BUSY);
    CHECK(xlink_kernel_deinit(&f.kernel) == XLINK_BUSY);
    run_until_idle(&f);
    CHECK(xlink_kernel_state(&f.kernel, node) == XLINK_KERNEL_DRAINED);
    CHECK(f.calls == 2 && f.seen[1].flow == f.flows[EMPTY].id);
    CHECK(xlink_kernel_state(&f.kernel, SIBLING) == XLINK_KERNEL_ACTIVE);
    CHECK(xlink_kernel_unbind(&f.kernel, node, gen) == XLINK_OK);
    CHECK(xlink_kernel_state(&f.kernel, node) == XLINK_KERNEL_UNBOUND);
    CHECK(xlink_kernel_bind(&f.kernel, node, gen) != XLINK_OK);
    CHECK(xlink_kernel_bind(&f.kernel, node, gen - 1) != XLINK_OK);
    CHECK(xlink_kernel_bind(&f.kernel, node, gen + 1) == XLINK_OK);
    CHECK(xlink_kernel_quiesce(&f.kernel, node, gen) != XLINK_OK);
    CHECK(xlink_kernel_unbind(&f.kernel, node, gen) != XLINK_OK);
    CHECK(xlink_kernel_state(&f.kernel, node) == XLINK_KERNEL_ACTIVE);
    CHECK(submit(&f, REQUEST, &req) == XLINK_DENIED);
    CHECK(sample(&f, MOTION, 0, velocity, 4, 2, 10) == XLINK_DENIED);

    xlink_kernel_message_t current =
        make_message(&f, MOTION, velocity, 4, &deadline);
    if (node == TARGET) {
        current.target_generation = gen + 1;
    } else {
        current.source_generation = gen + 1;
    }
    CHECK(submit(&f, MOTION, &current) == XLINK_OK);
    CHECK(sample(&f, EMPTY, 99, NULL, 0, 2, 0) == XLINK_DUPLICATE);
    CHECK(run(&f, 3, 1) == 1 && f.calls == 3);
    CHECK(f.seen[2].source_generation == current.source_generation);
    CHECK(f.seen[2].target_generation == current.target_generation);
    CHECK(f.seen[2].sequence == 0);
    for (size_t i = 0; i < NODE_COUNT; ++i) {
        uint16_t id_to_stop = f.nodes[i].id;
        uint64_t current_gen =
            generation(id_to_stop) + (uint64_t)(id_to_stop == node);
        CHECK(xlink_kernel_quiesce(&f.kernel, id_to_stop, current_gen) ==
              XLINK_OK);
    }
    run_until_idle(&f);
    for (size_t i = 0; i < NODE_COUNT; ++i) {
        uint16_t id_to_release = f.nodes[i].id;
        uint64_t current_gen =
            generation(id_to_release) + (uint64_t)(id_to_release == node);
        CHECK(xlink_kernel_state(&f.kernel, id_to_release) ==
              XLINK_KERNEL_DRAINED);
        CHECK(xlink_kernel_unbind(&f.kernel, id_to_release, current_gen) ==
              XLINK_OK);
    }
    CHECK(xlink_kernel_deinit(&f.kernel) == XLINK_OK);
    CHECK(xlink_kernel_state(&f.kernel, node) == XLINK_KERNEL_ABSENT);
    CHECK(f.calls == 3);
}

static void advance_other_owner(fixture_t* f, const xlink_kernel_flow_t* flow,
                                const xlink_kernel_message_t* message) {
    (void)flow;
    CHECK(f->peer && f->peer->calls == 0);
    CHECK(run(f->peer, 1, 1) == 1 && f->peer->calls == 1);
    CHECK(f->depth == 1 && f->calls == 1 && message->sequence == 0);
}

static void gap_and_multiple_executors(void) {
    fixture_t first;
    fixture_t second;
    setup(&first);
    configure(&second);
    second.config.domain = DOMAIN + 1;
    activate(&second);
    CHECK(sample(&first, MOTION, 0, velocity, 4, 0, 30) == XLINK_OK);
    CHECK(sample(&second, MOTION, 0, velocity, 4, 0, 30) == XLINK_OK);
    first.peer = &second;
    first.inspect = advance_other_owner;
    CHECK(run(&first, 1, 1) == 1 && second.calls == 1);
    CHECK(sample(&first, MOTION, 1024, velocity, 4, 1, 30) == XLINK_OK);
    CHECK(run(&first, 2, 1) == 1 && first.seen[1].sequence == 1024);
    CHECK(sample(&first, MOTION, 2049, velocity, 4, 2, 30) == XLINK_EXHAUSTED);
    CHECK(sample(&first, MOTION, 1025, velocity, 4, 2, 30) != XLINK_OK);
    CHECK(sample(&second, MOTION, 1, velocity, 4, 2, 30) == XLINK_OK);
    CHECK(run(&second, 3, 1) == 1 && second.calls == 2);
    CHECK(second.seen[1].sequence == 1 && first.calls == 2);
    uint64_t gen = generation(SOURCE);
    CHECK(xlink_kernel_quiesce(&first.kernel, SOURCE, gen) == XLINK_OK);
    run_until_idle(&first);
    CHECK(xlink_kernel_unbind(&first.kernel, SOURCE, gen) == XLINK_OK);
    CHECK(xlink_kernel_bind(&first.kernel, SOURCE, gen + 1) == XLINK_OK);
    uint64_t deadline = 30;
    xlink_kernel_message_t fresh =
        make_message(&first, MOTION, velocity, 4, &deadline);
    fresh.source_generation++;
    CHECK(submit(&first, MOTION, &fresh) == XLINK_OK);
    CHECK(run(&first, 4, 1) == 1 && first.seen[2].sequence == 0);
    CHECK(sample(&second, MOTION, 1, velocity, 4, 4, 30) == XLINK_DUPLICATE);
}

static void independent_flows_on_shared_endpoints(void) {
    fixture_t f;
    configure(&f);
    f.flows[HEARTBEAT].source = SOURCE;
    activate(&f);
    uint8_t other[] = {0x11, 0x22, 0x33, 0x44};
    CHECK(sample(&f, MOTION, 10, other, 4, 0, 20) == XLINK_OK);
    CHECK(sample(&f, HEARTBEAT, 10, other, 4, 0, 20) == XLINK_OK);
    CHECK(sample(&f, MOTION, 11, velocity, 4, 0, 20) == XLINK_OK);
    CHECK(sample(&f, MOTION, 1036, other, 4, 0, 20) == XLINK_EXHAUSTED);
    CHECK(sample(&f, HEARTBEAT, 10, other, 4, 1, 20) == XLINK_DUPLICATE);
    CHECK(run(&f, 2, 2) == 2 && f.calls == 2);
    bool saw_motion = false, saw_heartbeat = false;
    for (size_t i = 0; i < f.calls; ++i) {
        const observation_t* seen = &f.seen[i];
        if (seen->flow == f.flows[MOTION].id) {
            CHECK(seen->sequence == 11 && memcmp(seen->data, velocity, 4) == 0);
            saw_motion = true;
        } else {
            CHECK(seen->flow == f.flows[HEARTBEAT].id && seen->sequence == 10);
            CHECK(memcmp(seen->data, other, 4) == 0);
            saw_heartbeat = true;
        }
    }
    CHECK(saw_motion && saw_heartbeat);
    CHECK(sample(&f, MOTION, 12, velocity, 4, 3, 20) == XLINK_EXHAUSTED);
    CHECK(sample(&f, HEARTBEAT, 11, other, 4, 3, 20) == XLINK_OK);
    CHECK(run(&f, 4, 1) == 1 && f.calls == 3);
    CHECK(f.seen[2].flow == f.flows[HEARTBEAT].id && f.seen[2].sequence == 11);
}

/* The upper bounds use the public field widths. They exercise a runtime with
 * 510 scheduler positions and one node holding every one of its 255 Flows. */
static void receive_wide(void* context, const xlink_kernel_flow_t* flow,
                         const xlink_kernel_message_t* message) {
    unsigned* calls = context;
    ++*calls;
    CHECK(flow->id == UINT32_MAX && message->size == UINT16_MAX);
    CHECK(message->source_generation == UINT64_MAX &&
          message->target_generation == UINT64_MAX);
    for (size_t i = 0; i < UINT16_MAX; ++i) {
        CHECK(message->data[i] == (uint8_t)(i % 251U));
    }
}

static void maximum_storage_and_live_references(void) {
    xlink_kernel_t kernel = {0};
    xlink_kernel_node_t nodes[UINT8_MAX] = {0};
    xlink_kernel_flow_t flows[UINT8_MAX] = {0};
    xlink_kernel_slot_t slots[UINT8_MAX] = {0};
    uint8_t source[UINT16_MAX], storage[UINT16_MAX];
    unsigned calls = 0;
    for (size_t i = 0; i < UINT16_MAX; ++i) {
        source[i] = (uint8_t)(i % 251U);
    }
    for (unsigned i = 0; i < UINT8_MAX; ++i) {
        nodes[i].id = (uint16_t)(1U + i);
        flows[i] =
            (xlink_kernel_flow_t){.id = UINT32_MAX - (UINT8_MAX - 1U) + i,
                                  .source = 1,
                                  .source_endpoint = 1,
                                  .destination = nodes[i].id,
                                  .destination_endpoint = 2,
                                  .schema = 1,
                                  .window = 2,
                                  .kind = XLINK_KERNEL_SAMPLE,
                                  .receive = receive_wide,
                                  .context = &calls};
    }
    flows[UINT8_MAX - 1].size = UINT16_MAX;
    slots[UINT8_MAX - 1].capacity = UINT16_MAX;
    slots[UINT8_MAX - 1].data = storage;
    const xlink_kernel_config_t config = {.domain = 1,
                                          .nodes = nodes,
                                          .node_count = UINT8_MAX,
                                          .flows = flows,
                                          .flow_count = UINT8_MAX,
                                          .slots = slots};
    CHECK(xlink_kernel_init(&kernel, &config) == XLINK_OK);
    for (unsigned i = 0; i < UINT8_MAX; ++i) {
        CHECK(xlink_kernel_bind(&kernel, nodes[i].id, UINT64_MAX) == XLINK_OK);
    }
    xlink_kernel_message_t msg = {.source_generation = UINT64_MAX,
                                  .target_generation = UINT64_MAX,
                                  .data = source,
                                  .size = UINT16_MAX};
    CHECK(xlink_kernel_submit(&kernel, UINT32_MAX, &msg) == XLINK_OK);
    memset(source, 0, sizeof(source));
    size_t processed = 0;
    CHECK(xlink_kernel_step(&kernel, SIZE_MAX, &processed) == XLINK_OK &&
          processed == 1 && calls == 1);

    for (unsigned i = 0; i < UINT8_MAX; ++i) {
        msg.sequence = 1;
        msg.size = flows[i].size;
        CHECK(xlink_kernel_submit(&kernel, flows[i].id, &msg) == XLINK_OK);
    }
    msg.sequence = 2;
    CHECK(xlink_kernel_submit(&kernel, UINT32_MAX, &msg) == XLINK_OK);
    CHECK(xlink_kernel_quiesce(&kernel, 1, UINT64_MAX) == XLINK_OK);
    CHECK(xlink_kernel_step(&kernel, UINT8_MAX, &processed) == XLINK_OK &&
          processed == UINT8_MAX && calls == 1);
    CHECK(xlink_kernel_state(&kernel, 1) == XLINK_KERNEL_QUIESCING);
    CHECK(xlink_kernel_step(&kernel, 1, &processed) == XLINK_OK &&
          processed == 1);
    CHECK(xlink_kernel_unbind(&kernel, 1, UINT64_MAX) == XLINK_OK);
    CHECK(xlink_kernel_bind(&kernel, 1, 1) == XLINK_DENIED);
    CHECK(xlink_kernel_state(&kernel, UINT8_MAX) == XLINK_KERNEL_ACTIVE);
    CHECK(!xlink_kernel_ready(&kernel));
}

int main(void) {
    empty_runtime();
    admit_runtime_partition();
    binding_rollback();
    sample_copy_and_order();
    rpc_copy_and_reentry();
    typed_admission_and_clock();
    time_checked_at_each_delivery();
    quota_and_fairness();
    retire_one_endpoint(SOURCE);
    retire_one_endpoint(TARGET);
    gap_and_multiple_executors();
    independent_flows_on_shared_endpoints();
    maximum_storage_and_live_references();
    return 0;
}
