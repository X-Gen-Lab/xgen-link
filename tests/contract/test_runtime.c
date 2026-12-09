/**
 * \file            test_runtime.c
 * \brief           Verify the static application runtime through its public API
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/xlink.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    xlink_t runtime;
    unsigned calls;
    uint64_t now_us;
    uint32_t sequence;
    xlink_status_t nested;
    xlink_status_t close;
    uint8_t sample;
} fixture_t;

static uint64_t now(void* context) {
    return ((const fixture_t*)context)->now_us;
}

static void adopt(void* context, const xlink_kernel_flow_t* flow,
                  const xlink_kernel_message_t* message) {
    (void)flow;
    fixture_t* f = context;
    size_t work;
    ++f->calls;
    f->sample = message->data[0];
    f->sequence = message->sequence;
    f->nested = xlink_step(&f->runtime, 1, &work);
    f->close = xlink_deinit(&f->runtime);
}

static int samples(void) {
    fixture_t state = {0};
    xlink_kernel_node_t nodes[] = {{.id = 1}, {.id = 2}};
    const uint64_t generations[] = {1, 2};
    const xlink_kernel_flow_t flow = {.id = 10,
                                      .source = 1,
                                      .source_endpoint = 1,
                                      .destination = 2,
                                      .destination_endpoint = 2,
                                      .schema = 1,
                                      .size = 1,
                                      .kind = XLINK_KERNEL_SAMPLE,
                                      .window = 8,
                                      .timed = true,
                                      .receive = adopt,
                                      .context = &state};
    uint64_t deadline;
    uint8_t storage;
    xlink_kernel_slot_t slot = {
        .data = &storage, .capacity = 1, .expires_us = &deadline};
    const xlink_kernel_config_t kernel = {.domain = 1,
                                          .nodes = nodes,
                                          .node_count = 2,
                                          .flows = &flow,
                                          .slots = &slot,
                                          .flow_count = 1,
                                          .now = now,
                                          .clock_context = &state};
    uint32_t sequence = 99;
    xlink_config_t config = {.kernel = &kernel,
                             .node_generations = generations,
                             .sample_sequences = &sequence};
    const uint64_t invalid_generations[] = {1, 0};
    config.node_generations = invalid_generations;
    CHECK(xlink_init(&state.runtime, &config) == XLINK_INVALID);
    CHECK(sequence == 99 && !state.calls);
    config.node_generations = generations;
    CHECK(xlink_init(&state.runtime, &config) == XLINK_OK && sequence == 0);
    CHECK(xlink_init(&state.runtime, &config) == XLINK_BUSY);

    uint8_t sample = 31;
    CHECK(xlink_publish(&state.runtime, 10, &sample, 1) == XLINK_INVALID);
    CHECK(xlink_publish_until(&state.runtime, 10, &sample, 1, 2) == XLINK_OK);
    CHECK(xlink_publish_until(&state.runtime, 10, &sample, 2, 2) != XLINK_OK);
    CHECK(sequence == 1);
    size_t worked;
    CHECK(xlink_step(&state.runtime, 0, &worked) == XLINK_OK && !worked);
    CHECK(!state.calls);
    state.now_us = 2;
    CHECK(xlink_step(&state.runtime, 1, &worked) == XLINK_OK && worked == 1);
    CHECK(!state.calls);
    CHECK(xlink_publish_until(&state.runtime, 10, &sample, 1, 4) == XLINK_OK);
    sample = 0;
    CHECK(xlink_step(&state.runtime, 1, &worked) == XLINK_OK && worked == 1);
    CHECK(state.calls == 1 && state.sample == 31 && state.sequence == 1);
    CHECK(state.nested == XLINK_BUSY && state.close == XLINK_BUSY);
    CHECK(xlink_publish_until(&state.runtime, 10, &sample, 1, 5) == XLINK_OK);
    state.now_us = 1;
    CHECK(xlink_step(&state.runtime, 1, &worked) == XLINK_INVALID && !worked);
    state.now_us = 3;
    CHECK(xlink_runtime_drain(&state.runtime) == XLINK_DENIED);
    CHECK(xlink_runtime_quiesce(&state.runtime) == XLINK_OK);
    CHECK(xlink_runtime_quiesce(&state.runtime) == XLINK_OK);
    CHECK(xlink_publish_until(&state.runtime, 10, &sample, 1, 6) == XLINK_BUSY);
    CHECK(xlink_runtime_drain(&state.runtime) == XLINK_OK);
    CHECK(xlink_runtime_drain(&state.runtime) == XLINK_OK);
    CHECK(xlink_init(&state.runtime, &config) == XLINK_BUSY);
    CHECK(xlink_deinit(&state.runtime) == XLINK_OK);
    CHECK(state.calls == 1);
    return 0;
}

enum { SAMPLE = 10, EVENT = 11, RPC = 12, STREAM = 13 };

typedef struct {
    uint8_t bytes[96];
    size_t length;
    uint64_t deadline_us;
    bool busy;
    bool drop;
    unsigned sends;
} link_t;

typedef struct {
    fixture_t app;
    xlink_config_t assembly;
    xlink_kernel_config_t kernel;
    xlink_kernel_node_t nodes[2];
    xlink_kernel_flow_t sample;
    xlink_kernel_slot_t slot;
    uint64_t generations[2];
    uint32_t sequence;
    uint8_t sample_bytes;
    xlink_messaging_identity_t identity;
    xlink_delivery_t engine;
    xlink_delivery_config_t delivery;
    xlink_delivery_peer_t peer;
    xlink_delivery_binding_t bindings[2];
    xlink_delivery_pending_t pending;
    xlink_delivery_history_t history[2];
    xlink_runtime_delivery_t engines[1];
    uint8_t work_bytes[4];
    xlink_delivery_token_t request;
    unsigned events;
    unsigned requests;
    unsigned completions;
    uint8_t response;
    xlink_status_t last_status;

    xlink_stream_t stream;
    xlink_stream_config_t stream_config;
    xlink_runtime_stream_t streams[1];
    uint8_t chunk[2];
    uint8_t file[4];
    unsigned writes;
    unsigned finished;
    link_t link;
} endpoint_t;

static xlink_status_t send_record(void* context,
                                  const xlink_canonical_record_t* record,
                                  uint64_t deadline_us) {
    link_t* link = context;
    if (link->busy || link->length) {
        return XLINK_BUSY;
    }
    ++link->sends;
    if (link->drop) {
        link->drop = false;
        return XLINK_OK;
    }
    xlink_status_t status = xlink_canonical_encode(
        record, link->bytes, sizeof(link->bytes), &link->length);
    if (status == XLINK_OK) {
        link->deadline_us = deadline_us;
    }
    return status;
}

static xlink_status_t receive(endpoint_t* source, endpoint_t* target) {
    link_t* link = &source->link;
    xlink_canonical_record_t record;
    if (link->deadline_us <= target->app.now_us ||
        xlink_canonical_decode(link->bytes, link->length, &record) !=
            XLINK_OK) {
        return XLINK_CORRUPT;
    }
    xlink_status_t status =
        xlink_ingress(&target->app.runtime, &record, target->app.now_us, NULL);
    if (status != XLINK_BUSY) {
        link->length = 0;
    }
    return status;
}

static xlink_status_t event(void* context, xlink_delivery_token_t token,
                            const uint8_t* data, uint16_t size) {
    (void)token;
    endpoint_t* e = context;
    if (size != 1 || data[0] != 31) {
        return XLINK_CORRUPT;
    }
    ++e->events;
    return XLINK_OK;
}

static xlink_status_t request(void* context, xlink_delivery_token_t token,
                              const uint8_t* data, uint16_t size) {
    endpoint_t* e = context;
    if (size != 1 || data[0] != 41) {
        return XLINK_CORRUPT;
    }
    e->request = token;
    ++e->requests;
    return XLINK_OK;
}

static void complete(void* context, xlink_delivery_token_t token,
                     xlink_status_t status, uint8_t code, const uint8_t* data,
                     uint16_t size) {
    (void)token;
    endpoint_t* e = context;
    ++e->completions;
    e->last_status = status;
    if (status == XLINK_OK) {
        e->response = size == 1 ? data[0] : code;
    }
}

static xlink_status_t write_block(void* context, uint32_t offset,
                                  const uint8_t* data, uint16_t size) {
    endpoint_t* e = context;
    if (offset > sizeof(e->file) || size > sizeof(e->file) - offset) {
        return XLINK_NO_SPACE;
    }
    memcpy(e->file + offset, data, size);
    ++e->writes;
    return XLINK_OK;
}

static xlink_status_t finish_file(void* context, uint32_t total) {
    endpoint_t* e = context;
    if (total != sizeof(e->file)) {
        return XLINK_INVALID;
    }
    ++e->finished;
    return XLINK_OK;
}

static void configure(endpoint_t* e, bool tx) {
    static const xlink_runtime_reliable_t routes[] = {
        {.id = EVENT, .delivery = 0, .binding = 0},
        {.id = RPC, .delivery = 0, .binding = 1},
    };
    static const xlink_stream_receive_t sink = {.write = write_block,
                                                .finish = finish_file};
    uint16_t local = tx ? 1 : 2, remote = tx ? 2 : 1;
    e->nodes[0].id = local;
    e->nodes[1].id = remote;
    e->generations[0] = tx ? 7 : 9;
    e->generations[1] = tx ? 9 : 7;
    e->sample = (xlink_kernel_flow_t){.id = SAMPLE,
                                      .source = 1,
                                      .source_endpoint = 1,
                                      .destination = 2,
                                      .destination_endpoint = 2,
                                      .schema = 1,
                                      .size = 1,
                                      .kind = XLINK_KERNEL_SAMPLE,
                                      .window = 8,
                                      .receive = tx ? NULL : adopt,
                                      .context = &e->app};
    if (!tx) {
        e->slot =
            (xlink_kernel_slot_t){.data = &e->sample_bytes, .capacity = 1};
    }
    e->kernel = (xlink_kernel_config_t){.domain = 1,
                                        .nodes = e->nodes,
                                        .node_count = 2,
                                        .peer_count = 1,
                                        .flows = &e->sample,
                                        .slots = &e->slot,
                                        .flow_count = 1,
                                        .now = now,
                                        .clock_context = &e->app};
    e->peer = (xlink_delivery_peer_t){.node = remote,
                                      .generation = e->generations[1]};
    e->bindings[0] = (xlink_delivery_binding_t){
        .context = e,
        .receive = tx ? NULL : event,
        .complete = tx ? complete : NULL,
        .local_endpoint = local,
        .peer_endpoint = remote,
        .max_request = 1,
        .kind = XLINK_CANONICAL_EVENT,
        .ack_stage = XLINK_CANONICAL_DELIVERED,
        .incoming = !tx,
    };
    e->bindings[1] = e->bindings[0];
    e->bindings[1].receive = tx ? NULL : request;
    e->bindings[1].kind = XLINK_CANONICAL_REQUEST;
    e->bindings[1].ack_stage = 0;
    e->bindings[1].max_response = 1;
    e->pending =
        (xlink_delivery_pending_t){.bytes = e->work_bytes, .capacity = 1};
    for (unsigned i = 0; i < 2; ++i) {
        e->history[i] =
            (xlink_delivery_history_t){.request = &e->work_bytes[2U * i],
                                       .response = &e->work_bytes[2U * i + 1U],
                                       .request_capacity = 1,
                                       .response_capacity = 1};
    }
    e->delivery = (xlink_delivery_config_t){
        .generation = e->generations[0],
        .identity = &e->identity,
        .peers = &e->peer,
        .bindings = e->bindings,
        .pending = tx ? &e->pending : NULL,
        .history = tx ? NULL : e->history,
        .send = send_record,
        .send_context = &e->link,
        .retry_us = 5,
        .retry_span_us = 20,
        .residence_us = 15,
        .result_hold_us = 15,
        .domain = 1,
        .node = local,
        .peer_count = 1,
        .binding_count = 2,
        .pending_count = tx ? 1 : 0,
        .history_count = tx ? 0 : 2,
        .max_attempts = 2,
    };
    e->engines[0] =
        (xlink_runtime_delivery_t){.state = &e->engine, .config = &e->delivery};
    e->stream_config = (xlink_stream_config_t){
        .identity = &e->identity,
        .send = send_record,
        .send_context = &e->link,
        .receive = tx ? NULL : &sink,
        .receive_context = e,
        .buffer = e->chunk,
        .local = {.generation = e->generations[0],
                  .node = local,
                  .endpoint = 3},
        .remote = {.generation = e->generations[1],
                   .node = remote,
                   .endpoint = 3},
        .stream_id = 4,
        .total = 4,
        .window = 2,
        .initial_credit = 2,
        .retry_us = 5,
        .idle_us = 20,
        .residence_us = 15,
        .history_us = 35,
        .max_block = 2,
        .domain = 1,
        .max_attempts = 2,
    };
    e->streams[0] = (xlink_runtime_stream_t){
        .state = &e->stream, .config = &e->stream_config, .id = STREAM};
    e->assembly = (xlink_config_t){
        .kernel = &e->kernel,
        .node_generations = e->generations,
        .sample_sequences = &e->sequence,
        .deliveries = e->engines,
        .reliable = tx ? routes : NULL,
        .streams = e->streams,
        .send_sample = tx ? send_record : NULL,
        .send_context = &e->link,
        .delivery_count = 1,
        .reliable_count = tx ? 2 : 0,
        .stream_count = 1,
    };
}

static bool work(endpoint_t* e) {
    size_t worked;
    return xlink_step(&e->app.runtime, 1, &worked) == XLINK_OK && worked == 1;
}

static bool send_and_receive(endpoint_t* source, endpoint_t* target) {
    return work(source) && receive(source, target) == XLINK_OK;
}

static int exchange(void) {
    endpoint_t source = {0}, target = {0};
    configure(&source, true);
    configure(&target, false);
    xlink_t* a = &source.app.runtime;
    xlink_t* b = &target.app.runtime;
    source.stream_config.max_block = 0;
    source.sequence = 91;
    CHECK(xlink_init(a, &source.assembly) == XLINK_INVALID);
    CHECK(!a->config && !source.engine.config && !source.stream.config &&
          source.sequence == 91);
    source.stream_config.max_block = sizeof(source.chunk);
    CHECK(xlink_init(a, &source.assembly) == XLINK_OK);
    CHECK(xlink_init(b, &target.assembly) == XLINK_OK);

    uint8_t payload = 19;
    source.link.busy = true;
    CHECK(xlink_publish(a, SAMPLE, &payload, 1) == XLINK_BUSY);
    CHECK(!source.sequence && !source.link.sends);
    source.link.busy = false;
    CHECK(xlink_publish(a, SAMPLE, &payload, 1) == XLINK_OK);
    payload = 0;
    CHECK(receive(&source, &target) == XLINK_OK && !target.app.calls);
    CHECK(work(&target));
    CHECK(target.app.calls == 1 && target.app.sample == 19 &&
          !target.app.sequence);

    xlink_delivery_token_t token = {.generation = 33, .id = 55};
    payload = 31;
    CHECK(xlink_rpc_call(a, EVENT, &payload, 1, 30, &token) ==
          XLINK_UNSUPPORTED);
    CHECK(token.generation == 33 && token.id == 55);
    CHECK(xlink_event_send(a, EVENT, &payload, 1, 30, &token) == XLINK_OK);
    CHECK(xlink_next_deadline(a, &source.link.deadline_us) == XLINK_OK &&
          source.link.deadline_us == 0);
    payload = 0;
    CHECK(send_and_receive(&source, &target) && !target.events);
    CHECK(work(&target) && target.events == 1 && !source.completions);
    CHECK(send_and_receive(&target, &source));
    CHECK(source.completions == 1 &&
          source.response == XLINK_CANONICAL_DELIVERED);

    payload = 41;
    CHECK(xlink_rpc_call(a, RPC, &payload, 1, 30, &token) == XLINK_OK);
    CHECK(send_and_receive(&source, &target) && !target.requests);
    CHECK(work(&target) && target.requests == 1);
    uint8_t response = 42;
    CHECK(xlink_rpc_reply(b, 2, target.request, 0, &response, 1) == XLINK_OK);
    target.link.drop = true;
    CHECK(work(&target) && !target.link.length);
    source.app.now_us = target.app.now_us = 5;
    CHECK(work(&source));
    CHECK(receive(&source, &target) == XLINK_DUPLICATE);
    CHECK(send_and_receive(&target, &source));
    CHECK(source.completions == 2 && target.requests == 1 &&
          source.response == 42);

    CHECK(xlink_runtime_stream_open(a, STREAM) == XLINK_OK);
    CHECK(send_and_receive(&source, &target));
    CHECK(send_and_receive(&target, &source));
    uint8_t chunk[] = {1, 2};
    CHECK(xlink_runtime_stream_write(a, STREAM, chunk, sizeof(chunk)) ==
          XLINK_OK);
    memset(chunk, 0, sizeof(chunk));
    CHECK(send_and_receive(&source, &target));
    CHECK(send_and_receive(&target, &source));
    chunk[0] = 3;
    chunk[1] = 4;
    CHECK(xlink_runtime_stream_write(a, STREAM, chunk, sizeof(chunk)) ==
          XLINK_BUSY);
    CHECK(xlink_runtime_stream_grant(b, STREAM, sizeof(target.file)) ==
          XLINK_OK);
    CHECK(send_and_receive(&target, &source));
    CHECK(xlink_runtime_stream_write(a, STREAM, chunk, sizeof(chunk)) ==
          XLINK_OK);
    CHECK(send_and_receive(&source, &target));
    CHECK(send_and_receive(&target, &source));
    CHECK(xlink_runtime_stream_finish(a, STREAM) == XLINK_OK);
    CHECK(send_and_receive(&source, &target));
    CHECK(send_and_receive(&target, &source));
    xlink_stream_progress_t progress;
    CHECK(xlink_runtime_stream_progress(a, STREAM, &progress) == XLINK_OK &&
          progress.phase == XLINK_STREAM_FINISHED &&
          progress.outcome == XLINK_OK);
    CHECK(target.writes == 2 && target.finished == 1);
    const uint8_t expected[] = {1, 2, 3, 4};
    CHECK(memcmp(target.file, expected, sizeof(expected)) == 0);

    source.app.now_us = target.app.now_us = 36;
    CHECK(xlink_rpc_call(a, RPC, &payload, 1, 60, &token) == XLINK_OK);
    CHECK(send_and_receive(&source, &target));
    CHECK(work(&target) && target.requests == 2);
    CHECK(xlink_deinit(b) == XLINK_BUSY);
    CHECK(xlink_rpc_reply(b, 2, target.request, 0, &response, 1) == XLINK_OK);
    CHECK(xlink_deinit(a) == XLINK_BUSY && source.completions == 3 &&
          source.last_status == XLINK_CANCELLED);
    CHECK(xlink_rpc_call(a, RPC, &payload, 1, 60, &token) == XLINK_BUSY);
    CHECK(xlink_deinit(b) == XLINK_BUSY);
    uint64_t wake;
    CHECK(xlink_next_deadline(a, &wake) == XLINK_OK && wake == 41);
    source.app.now_us = target.app.now_us = wake;
    CHECK(xlink_deinit(a) == XLINK_OK);
    CHECK(xlink_deinit(b) == XLINK_OK);
    return 0;
}

int main(void) {
    return samples() || exchange();
}
