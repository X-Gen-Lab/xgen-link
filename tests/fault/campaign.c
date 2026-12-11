/**
 * \file            campaign.c
 * \brief           Long-lived reference runtime with injected link and ordering
 * faults \author          X-Gen Lab \version         4.0.0 \date 2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/uart/uart.h>
#include <xlink/bindings/udp/udp.h>
#include <xlink/runtime/system_runtime.h>

#ifdef XLINK_TEST_FABRIC
#include <stdatomic.h>
#include <xlink/fabric/ipc.h>
#endif

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            exit(1);                                                           \
        }                                                                      \
    } while (0)

enum {
    SAMPLE = 11,
    RPC = 12,
    RECORD = 96,
    UART = 2 * (RECORD + 4) + 1,
    BATCH = 64
};

typedef struct {
    xlink_t runtime;
    xlink_config_t config;
    xlink_system_t system;
    xlink_deployment_t deployment;
    xlink_system_stage_t stage;
    xlink_system_runtime_t app;
    xlink_system_runtime_job_t jobs[2];
    xlink_exec_task_t tasks[3];
    xlink_exec_slot_t work_slots[3];
    xlink_kernel_config_t kernel;
    xlink_kernel_node_t nodes[2];
    uint64_t generations[2];
    uint32_t sequence;
    xlink_kernel_flow_t flow;
    xlink_kernel_slot_t slot;
    uint8_t sample;
    uint8_t adopted;
    uint64_t expiry;
    xlink_delivery_t engine;
    xlink_delivery_config_t delivery;
    xlink_messaging_identity_t identity;
    xlink_runtime_delivery_t runtime_delivery;
    xlink_delivery_peer_t peer;
    xlink_delivery_binding_t binding;
    xlink_delivery_pending_t pending;
    xlink_delivery_history_t history;
    uint8_t payload[2];
    xlink_delivery_token_t request;
    uint8_t result;
    uint64_t samples;
    uint64_t effects;
    uint64_t completions;
    uint64_t background;
} endpoint_t;

typedef struct {
    endpoint_t client;
    endpoint_t server;
    xlink_uart_tx_t tx;
    xlink_uart_rx_t rx;
    xlink_udp_t udp;
    xlink_uart_tx_config_t tx_config;
    xlink_uart_rx_config_t rx_config;
    xlink_udp_config_t udp_config;
    uint8_t uart_tx[UART];
    uint8_t uart_rx[RECORD + 4];
    uint8_t serial[UART];
    size_t serial_size;
    uint8_t wire[RECORD];
    uint8_t datagram_rx[RECORD];
    uint16_t wire_size;
    bool drop_reply;
    uint64_t now;
    uint64_t sample_expiry;
    uint64_t rounds;
    uint64_t restarts;
    uint64_t epoch;
    uint64_t expired;
    uint64_t bad_crc;
    uint64_t stale;
    uint64_t dropped;
#ifdef XLINK_TEST_FABRIC
    xlink_fabric_ipc_t ipc;
    xlink_fabric_ipc_config_t ipc_config;
    xlink_fabric_ipc_sender_t sender;
    xlink_fabric_ipc_receiver_t receiver;
    xlink_fabric_ipc_slot_t ipc_slots[2];
    uint8_t ipc_payload[2 * RECORD];
    uint64_t ipc_copies;
    uint64_t ipc_fences;
    uint64_t ipc_stale;
    bool delay_fence;
#endif
} campaign_t;

static uint64_t now(void* context) {
    return ((const campaign_t*)context)->now;
}

static void sample_use(void* context, const xlink_kernel_flow_t* flow,
                       const xlink_kernel_message_t* message) {
    (void)flow;
    endpoint_t* ep = context;
    CHECK(message->size == 1);
    ep->adopted = message->data[0];
    ++ep->samples;
}

static xlink_status_t call_effect(void* context, xlink_delivery_token_t token,
                                  const uint8_t* data, uint16_t size) {
    endpoint_t* ep = context;
    CHECK(size == 1);
    ep->request = token;
    ep->result = (uint8_t)(data[0] ^ 0x55U);
    ++ep->effects;
    return XLINK_OK;
}

static void call_complete(void* context, xlink_delivery_token_t token,
                          xlink_status_t status, uint8_t outcome,
                          const uint8_t* data, uint16_t size) {
    (void)token;
    endpoint_t* ep = context;
    CHECK(status == XLINK_OK && !outcome && size == 1 && data[0] == ep->result);
    ++ep->completions;
}

static xlink_status_t uart_write(void* context, const uint8_t* data,
                                 size_t size, size_t* written) {
    campaign_t* c = context;
    size_t copy = size < 7 ? size : 7;
    CHECK(copy <= sizeof(c->serial) - c->serial_size);
    memcpy(c->serial + c->serial_size, data, copy);
    c->serial_size += copy;
    *written = copy;
    return XLINK_OK;
}

static xlink_status_t udp_write(void* context, const uint8_t* data,
                                uint16_t size) {
    campaign_t* c = context;
    if (c->drop_reply) {
        c->drop_reply = false;
        ++c->dropped;
        return XLINK_OK;
    }
    CHECK(!c->wire_size && size <= sizeof(c->wire));
    memcpy(c->wire, data, size);
    c->wire_size = size;
    return XLINK_OK;
}

static xlink_status_t udp_read(void* context, uint8_t* data, uint16_t capacity,
                               uint16_t* size) {
    campaign_t* c = context;
    CHECK(c->wire_size <= capacity);
    if (!c->wire_size) {
        return XLINK_BUSY;
    }
    memcpy(data, c->wire, c->wire_size);
    *size = c->wire_size;
    c->wire_size = 0;
    return XLINK_OK;
}

static xlink_status_t ingress(campaign_t* c, endpoint_t* target,
                              const xlink_record_t* wire) {
    xlink_canonical_record_t record;
    CHECK(xlink_canonical_decode(wire->data, wire->size, &record) == XLINK_OK);
    const uint64_t* expires =
        record.kind == XLINK_CANONICAL_SAMPLE ? &c->sample_expiry : NULL;
    return xlink_ingress(&target->runtime, &record, wire->first_us, expires);
}

static xlink_status_t uart_accept(void* context, const xlink_record_t* record) {
    campaign_t* c = context;
#ifdef XLINK_TEST_FABRIC
    const xlink_status_t status =
        xlink_fabric_ipc_submit(&c->sender, record, c->now);
    if (status == XLINK_OK) {
        ++c->ipc_copies;
    }
    return status;
#else
    return ingress(c, &c->server, record);
#endif
}

#ifdef XLINK_TEST_FABRIC
static atomic_flag s_ipc_guard = ATOMIC_FLAG_INIT;

static bool ipc_enter(void* context) {
    atomic_flag* guard = context;
    return !atomic_flag_test_and_set_explicit(guard, memory_order_acquire);
}

static void ipc_leave(void* context) {
    atomic_flag* guard = context;
    atomic_flag_clear_explicit(guard, memory_order_release);
}

static xlink_status_t ipc_receive(void* context, const xlink_record_t* record) {
    campaign_t* c = context;
    return ingress(c, &c->server, record);
}

static void ipc_bind(campaign_t* c) {
    c->ipc_config.sync =
        (xlink_fabric_sync_t){ipc_enter, ipc_leave, &s_ipc_guard};
    c->ipc_config.slots = c->ipc_slots;
    c->ipc_config.payload = c->ipc_payload;
    c->ipc_config.payload_bytes = sizeof(c->ipc_payload);
    c->ipc_config.capacity = 2U;
    c->ipc_config.max_record = RECORD;
    c->ipc_config.mode = XLINK_FABRIC_FIFO;
    ++c->ipc_config.generation;
    c->ipc_config.source =
        (xlink_fabric_domain_identity_t){.device_id = 2U,
                                         .boot_incarnation = 1U,
                                         .domain_id = 1U,
                                         .generation = 1U};
    c->ipc_config.target =
        (xlink_fabric_domain_identity_t){.device_id = 2U,
                                         .boot_incarnation = 1U,
                                         .domain_id = 2U,
                                         .generation = c->restarts + 1U};
    CHECK(xlink_fabric_ipc_init(&c->ipc, &c->ipc_config) == XLINK_OK);
    c->sender =
        (xlink_fabric_ipc_sender_t){.channel = &c->ipc,
                                    .generation = c->ipc_config.generation,
                                    .source = c->ipc_config.source,
                                    .target = c->ipc_config.target};
    c->receiver =
        (xlink_fabric_ipc_receiver_t){.channel = &c->ipc,
                                      .generation = c->ipc_config.generation,
                                      .source = c->ipc_config.source,
                                      .target = c->ipc_config.target};
}

static xlink_status_t ipc_last_access(void* context, uint64_t generation) {
    campaign_t* c = context;
    CHECK(generation == c->receiver.generation);
    if (c->delay_fence) {
        c->delay_fence = false;
        return XLINK_BUSY;
    }
    CHECK(xlink_system_state(&c->server.system) == XLINK_SYSTEM_STOPPED);
    /* The harness drives both the UART owner and the application owner
       synchronously. No provider or work item retains these endpoints. */
    ++c->ipc_fences;
    return XLINK_OK;
}

static void ipc_retire(campaign_t* c) {
    uint64_t generation = c->ipc_config.generation;
    CHECK(xlink_fabric_ipc_quiesce(&c->ipc, generation) == XLINK_OK);
    c->delay_fence = true;
    CHECK(xlink_fabric_ipc_retire(&c->ipc, generation, false, ipc_last_access,
                                  c) == XLINK_BUSY);
    CHECK(xlink_fabric_ipc_retire(&c->ipc, generation, false, ipc_last_access,
                                  c) == XLINK_OK);
}
#endif

static xlink_status_t udp_accept(void* context, const xlink_record_t* record) {
    campaign_t* c = context;
    return ingress(c, &c->client, record);
}

static xlink_status_t send_record(void* context,
                                  const xlink_canonical_record_t* record,
                                  uint64_t deadline) {
    campaign_t* c = context;
    uint8_t bytes[RECORD];
    size_t size;
    CHECK(xlink_canonical_encode(record, bytes, sizeof(bytes), &size) ==
          XLINK_OK);
    xlink_record_t wire = {bytes, (uint16_t)size, c->now, deadline};
    if (record->kind == XLINK_CANONICAL_SAMPLE) {
        c->sample_expiry = deadline;
    }
    return record->source == 1 ? xlink_uart_tx_submit(&c->tx, &wire, c->now)
                               : xlink_udp_submit(&c->udp, &wire, c->now);
}

static void step(endpoint_t* endpoint) {
    const xlink_exec_budget_t budget = {1, 8, 1, 1};
    xlink_exec_result_t result;
    CHECK(xlink_system_poll(&endpoint->system, &budget, &result) == XLINK_OK &&
          result.work_items == 1 && !endpoint->background);
}

static xlink_status_t serial_deliver(campaign_t* c, bool corrupt) {
    /* The byte provider owns its copy. Limit the number of prefix writes to
       initial capacity rather than spinning if progress stalls. */
    for (unsigned i = 0; i < UART && xlink_uart_tx_pending(&c->tx); ++i) {
        CHECK(xlink_uart_tx_step(&c->tx, c->now) == XLINK_OK);
    }
    CHECK(!xlink_uart_tx_pending(&c->tx) && c->serial_size);
    if (corrupt) {
        c->serial[0] ^= 1;
    }
    size_t consumed = 0;
    xlink_status_t status = xlink_uart_rx_feed(
        &c->rx, c->serial, c->serial_size, c->now, c->now, &consumed);
    CHECK(consumed == c->serial_size);
    c->serial_size = 0;
#ifdef XLINK_TEST_FABRIC
    if (status == XLINK_OK) {
        status = xlink_fabric_ipc_rx_step(&c->receiver, c->now, ipc_receive, c);
    }
#endif
    return status;
}

static bool background_ready(void* context, uint64_t time,
                             xlink_exec_window_t* window) {
    (void)context;
    *window = (xlink_exec_window_t){time, UINT64_MAX};
    return true;
}

static xlink_status_t background_step(void* context, uint64_t time) {
    (void)time;
    endpoint_t* ep = context;
    ++ep->background;
    return XLINK_OK;
}

static void configure(campaign_t* c, endpoint_t* ep, bool client) {
    static const xlink_runtime_reliable_t route = {RPC, 0, 0};
    const uint16_t local = client ? 1 : 2, remote = client ? 2 : 1;
    ep->nodes[0].id = local;
    ep->nodes[1].id = remote;
    ep->generations[0] = c->epoch + local;
    ep->generations[1] = c->epoch + remote;
    ep->flow = (xlink_kernel_flow_t){.id = SAMPLE,
                                     .source = 1,
                                     .destination = 2,
                                     .source_endpoint = 1,
                                     .destination_endpoint = 2,
                                     .schema = 1,
                                     .size = 1,
                                     .kind = XLINK_KERNEL_SAMPLE,
                                     .window = 8,
                                     .timed = true,
                                     .receive = client ? NULL : sample_use,
                                     .context = ep};
    if (!client) {
        ep->slot = (xlink_kernel_slot_t){
            .data = &ep->sample, .capacity = 1, .expires_us = &ep->expiry};
    }
    ep->kernel = (xlink_kernel_config_t){.domain = 1,
                                         .nodes = ep->nodes,
                                         .node_count = 2,
                                         .peer_count = 1,
                                         .flows = &ep->flow,
                                         .slots = &ep->slot,
                                         .flow_count = 1,
                                         .now = now,
                                         .clock_context = c};
    ep->peer = (xlink_delivery_peer_t){.node = remote,
                                       .generation = ep->generations[1]};
    ep->binding =
        (xlink_delivery_binding_t){.context = ep,
                                   .receive = client ? NULL : call_effect,
                                   .complete = client ? call_complete : NULL,
                                   .local_endpoint = local,
                                   .peer_endpoint = remote,
                                   .max_request = 1,
                                   .max_response = 1,
                                   .kind = XLINK_CANONICAL_REQUEST,
                                   .incoming = !client};
    ep->pending =
        (xlink_delivery_pending_t){.bytes = ep->payload, .capacity = 1};
    ep->history = (xlink_delivery_history_t){.request = &ep->payload[0],
                                             .response = &ep->payload[1],
                                             .request_capacity = 1,
                                             .response_capacity = 1};
    ep->delivery =
        (xlink_delivery_config_t){.generation = ep->generations[0],
                                  .identity = &ep->identity,
                                  .peers = &ep->peer,
                                  .bindings = &ep->binding,
                                  .pending = client ? &ep->pending : NULL,
                                  .history = client ? NULL : &ep->history,
                                  .send = send_record,
                                  .send_context = c,
                                  .retry_us = 5,
                                  .retry_span_us = 20,
                                  .residence_us = 15,
                                  .result_hold_us = 15,
                                  .domain = 1,
                                  .node = local,
                                  .peer_count = 1,
                                  .binding_count = 1,
                                  .pending_count = client ? 1 : 0,
                                  .history_count = client ? 0 : 1,
                                  .max_attempts = 2};
    ep->runtime_delivery = (xlink_runtime_delivery_t){.state = &ep->engine,
                                                      .config = &ep->delivery};
    ep->config = (xlink_config_t){.kernel = &ep->kernel,
                                  .node_generations = ep->generations,
                                  .sample_sequences = &ep->sequence,
                                  .deliveries = &ep->runtime_delivery,
                                  .reliable = client ? &route : NULL,
                                  .send_sample = client ? send_record : NULL,
                                  .send_context = c,
                                  .delivery_count = 1,
                                  .reliable_count = client ? 1 : 0};
    ep->app = (xlink_system_runtime_t){.runtime = &ep->runtime,
                                       .config = &ep->config};
    ep->stage = (xlink_system_stage_t){.ops = &xlink_system_runtime_stage,
                                       .context = &ep->app};
    ep->jobs[0] = (xlink_system_runtime_job_t){.app = &ep->app,
                                               .service = XLINK_RUNTIME_FLOW};
    ep->jobs[1] = (xlink_system_runtime_job_t){
        .app = &ep->app, .service = XLINK_RUNTIME_DELIVERY};
    ep->tasks[0] = (xlink_exec_task_t){.ready = xlink_system_runtime_ready,
                                       .run = xlink_system_runtime_run,
                                       .context = &ep->jobs[0],
                                       .wcet_us = 1,
                                       .stage = 0,
                                       .service = XLINK_EXEC_REALTIME};
    ep->tasks[1] = (xlink_exec_task_t){.ready = xlink_system_runtime_ready,
                                       .run = xlink_system_runtime_run,
                                       .context = &ep->jobs[1],
                                       .wcet_us = 1,
                                       .stage = 0,
                                       .service = XLINK_EXEC_TRANSACTIONAL,
                                       .flags = XLINK_EXEC_DRAIN};
    ep->tasks[2] = (xlink_exec_task_t){.ready = background_ready,
                                       .run = background_step,
                                       .context = ep,
                                       .wcet_us = 1,
                                       .period_us = 1,
                                       .burst = 1,
                                       .stage = XLINK_EXEC_UNATTACHED,
                                       .service = XLINK_EXEC_BACKGROUND};
    ep->deployment = (xlink_deployment_t){.stages = &ep->stage,
                                          .tasks = ep->tasks,
                                          .now = now,
                                          .clock_context = c,
                                          .generation = ep->generations[0],
                                          .scan_us = 1,
                                          .stage_count = 1,
                                          .task_count = 3};
    xlink_workspace_t workspace = {.tasks = ep->work_slots, .task_capacity = 3};
    CHECK(xlink_system_init(&ep->system, &ep->deployment, &workspace) ==
          XLINK_OK);
    CHECK(xlink_system_start(&ep->system) == XLINK_OK);
}

static void scenario(campaign_t* c) {
    endpoint_t* a = &c->client;
    endpoint_t* b = &c->server;
    uint8_t current = c->rounds % 2 == 0 ? 0xc0 : 0xdb;
    ++c->now;
    CHECK(xlink_publish_until(&a->runtime, SAMPLE, &current, 1, c->now + 2) ==
          XLINK_OK);
    CHECK(serial_deliver(c, false) == XLINK_OK);
    step(b);
    CHECK(b->samples == c->rounds + 1 && b->adopted == current);

    CHECK(xlink_publish_until(&a->runtime, SAMPLE, &current, 1, c->now + 2) ==
          XLINK_OK);
    CHECK(serial_deliver(c, true) == XLINK_CORRUPT);
    ++c->bad_crc;
    CHECK(xlink_publish_until(&a->runtime, SAMPLE, &current, 1, c->now + 2) ==
          XLINK_OK);
    CHECK(serial_deliver(c, false) == XLINK_OK);
    c->now += 2;
    step(b);
    CHECK(b->samples == c->rounds + 1);
    ++c->expired;

    xlink_delivery_token_t token;
    CHECK(xlink_rpc_call(&a->runtime, RPC, &current, 1, c->now + 30, &token) ==
          XLINK_OK);
    a->result = (uint8_t)(current ^ 0x55U);
    step(a);
    CHECK(serial_deliver(c, false) == XLINK_OK);
    step(b);
    CHECK(b->effects == c->rounds + 1);
    CHECK(xlink_rpc_reply(&b->runtime, 2, b->request, 0, &b->result, 1) ==
          XLINK_OK);
    c->drop_reply = true;
    step(b);
    CHECK(!c->drop_reply && !c->wire_size);
    c->now += 5;
    step(a);
    CHECK(serial_deliver(c, false) == XLINK_DUPLICATE);
    step(b);
    CHECK(xlink_udp_rx_step(&c->udp, c->now) == XLINK_OK);
    CHECK(a->completions == c->rounds + 1 && b->effects == c->rounds + 1);
    ++c->rounds;
    c->now += 40;
}

static void restart(campaign_t* c) {
    uint8_t value = 0;
    const xlink_canonical_record_t old = {
        .domain = 1,
        .source = 1,
        .destination = 2,
        .source_endpoint = 1,
        .destination_endpoint = 2,
        .source_generation = c->client.generations[0],
        .target_generation = c->server.generations[0],
        .identity.sequence = c->client.sequence + 1,
        .kind = XLINK_CANONICAL_SAMPLE,
        .payload = &value,
        .payload_size = 1,
    };
    CHECK(xlink_system_stop(&c->client.system) == XLINK_OK);
    CHECK(xlink_system_stop(&c->server.system) == XLINK_OK);
#ifdef XLINK_TEST_FABRIC
    xlink_fabric_ipc_sender_t stale_sender = c->sender;
    ipc_retire(c);
#endif
    c->epoch += 2;
    ++c->restarts;
    c->client.identity = (xlink_messaging_identity_t){0};
    c->server.identity = (xlink_messaging_identity_t){0};
    configure(c, &c->client, true);
    configure(c, &c->server, false);
#ifdef XLINK_TEST_FABRIC
    ipc_bind(c);
    const xlink_record_t stale_record = {&value, 1U, c->now, c->now + 3U};
    CHECK(xlink_fabric_ipc_submit(&stale_sender, &stale_record, c->now) ==
          XLINK_DENIED);
    ++c->ipc_stale;
#endif
    CHECK(send_record(c, &old, c->now + 3) == XLINK_OK);
    CHECK(serial_deliver(c, false) == XLINK_DENIED);
    ++c->stale;
}

static void init(campaign_t* c) {
    c->epoch = 7;
    c->tx_config = (xlink_uart_tx_config_t){.storage = c->uart_tx,
                                            .capacity = sizeof(c->uart_tx),
                                            .max_record = RECORD,
                                            .write = uart_write,
                                            .context = c};
    c->rx_config = (xlink_uart_rx_config_t){.storage = c->uart_rx,
                                            .capacity = sizeof(c->uart_rx),
                                            .max_record = RECORD,
                                            .residence_us = 20,
                                            .accept = uart_accept,
                                            .context = c};
    c->udp_config = (xlink_udp_config_t){.storage = c->datagram_rx,
                                         .capacity = sizeof(c->datagram_rx),
                                         .max_datagram = RECORD,
                                         .residence_us = 20,
                                         .read = udp_read,
                                         .write = udp_write,
                                         .io_context = c,
                                         .accept = udp_accept,
                                         .accept_context = c};
    CHECK(xlink_uart_tx_init(&c->tx, &c->tx_config) == XLINK_OK);
    CHECK(xlink_uart_rx_init(&c->rx, &c->rx_config) == XLINK_OK);
    CHECK(xlink_udp_init(&c->udp, &c->udp_config) == XLINK_OK);
#ifdef XLINK_TEST_FABRIC
    ipc_bind(c);
#endif
    configure(c, &c->client, true);
    configure(c, &c->server, false);
}

static void run_batch(campaign_t* c) {
    for (unsigned i = 0; i < BATCH; ++i) {
        scenario(c);
    }
    restart(c);
    printf(
        "{\"rounds\":%" PRIu64 ",\"samples\":%" PRIu64 ",\"expired\":%" PRIu64
        ",\"bad_crc\":%" PRIu64 ",\"effects\":%" PRIu64
        ",\"completions\":%" PRIu64 ",\"dropped\":%" PRIu64
        ",\"restarts\":%" PRIu64 ",\"stale\":%" PRIu64,
        c->rounds, c->server.samples, c->expired, c->bad_crc, c->server.effects,
        c->client.completions, c->dropped, c->restarts, c->stale);
#ifdef XLINK_TEST_FABRIC
    printf(",\"ipc_copies\":%" PRIu64 ",\"ipc_fences\":%" PRIu64
           ",\"ipc_stale\":%" PRIu64,
           c->ipc_copies, c->ipc_fences, c->ipc_stale);
#endif
    puts("}");
    CHECK(fflush(stdout) == 0);
}

int main(void) {
    campaign_t state = {0};
    init(&state);
    char command[8];
    while (fgets(command, sizeof(command), stdin)) {
        if (strcmp(command, "stop\n") == 0) {
            CHECK(xlink_system_stop(&state.client.system) == XLINK_OK);
            CHECK(xlink_system_stop(&state.server.system) == XLINK_OK);
#ifdef XLINK_TEST_FABRIC
            ipc_retire(&state);
#endif
            CHECK(xlink_uart_tx_deinit(&state.tx) == XLINK_OK);
            CHECK(xlink_uart_rx_deinit(&state.rx) == XLINK_OK);
            CHECK(xlink_udp_deinit(&state.udp) == XLINK_OK);
            return 0;
        }
        CHECK(strcmp(command, "step\n") == 0);
        run_batch(&state);
    }
    return 1;
}
