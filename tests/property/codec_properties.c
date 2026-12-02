/**
 * \file            codec_properties.c
 * \brief           Replayable wire, stream and lossy endpoint properties
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/messaging.h>
#include <xlink/runtime.h>
#include <xlink/wire.h>

#define PACKET_BYTES 224U
#define CALLS        4U
#define PIPE_SLOTS   12U

static uint32_t s_seed;
static uint32_t s_random;
static unsigned s_case;

/* A failure identifies the complete deterministic schedule, including loss
 * and handler timing. Run xlink_properties with the printed decimal seed. */
#define CHECK(expression)                                                      \
    do {                                                                       \
        if (!(expression)) {                                                   \
            fprintf(stderr, "seed %lu case %u line %d: %s\n",                  \
                    (unsigned long)s_seed, s_case, __LINE__, #expression);     \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

static uint32_t next_random(void) {
    uint32_t x = s_random;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    s_random = x;
    return x;
}

typedef struct {
    uint8_t data[PACKET_BYTES];
    size_t length;
} packet_t;

static void random_bytes(uint8_t* bytes, size_t size) {
    for (size_t i = 0U; i < size; ++i) {
        bytes[i] = (uint8_t)next_random();
    }
}

static void make_packet(packet_t* packet) {
    uint8_t extensions[48], payload[112];
    uint8_t kind = (uint8_t)(XLINK_DATA + next_random() % 6U);
    bool group =
        (kind == XLINK_DATA || kind == XLINK_EVENT) && next_random() % 4U == 0U;
    bool secure = !group && (next_random() & 1U);
    bool reliable =
        !group &&
        (kind == XLINK_REQUEST || kind == XLINK_STREAM ||
         ((kind == XLINK_EVENT || kind == XLINK_DATA) && (next_random() & 1U)));
    size_t ext = 0U;
    if (next_random() & 1U) {
        uint8_t n = (uint8_t)(next_random() % 9U);
        extensions[ext++] = 0x40U;
        extensions[ext++] = n;
        random_bytes(extensions + ext, n);
        ext += n;
    }
    if (kind == XLINK_RESPONSE || kind == XLINK_ACK) {
        uint32_t session = next_random() | 1U;
        uint16_t sequence = (uint16_t)next_random();
        xlink_wire_reference(extensions + ext, session, sequence);
        ext += XLINK_REFERENCE_SIZE;
    }
    if (secure) {
        extensions[ext++] = XLINK_EXT_SECURITY;
        extensions[ext++] = XLINK_SECURITY_TLV_SIZE - 2U;
        random_bytes(extensions + ext, XLINK_SECURITY_TLV_SIZE - 2U);
        ext += XLINK_SECURITY_TLV_SIZE - 2U;
    }
    size_t length = kind == XLINK_ACK ? 0U : next_random() % 96U;
    if (secure) {
        length += XLINK_AEAD_TAG_SIZE;
    }
    random_bytes(payload, length);
    xlink_msg_t message = {
        .type = kind,
        .flags = (uint8_t)((secure ? XLINK_F_SECURE : 0U) |
                           (reliable ? XLINK_F_RELIABLE : 0U)),
        .extensions = extensions,
        .extensions_len = (uint8_t)ext,
        .payload = payload,
        .payload_len = (uint16_t)length,
    };
    /* Consume the generator in independent full expressions so a seed
     * produces the same sequence on different C compilers. */
    message.source = (uint16_t)(1U + next_random() % XLINK_UNICAST_MAX);
    message.destination =
        group ? (uint16_t)(XLINK_GROUP_MIN | (uint16_t)next_random())
              : (uint16_t)(1U + next_random() % XLINK_UNICAST_MAX);
    message.port = (uint16_t)next_random();
    message.sequence = (uint16_t)next_random();
    message.session = next_random() | 1U;
    message.hops = (uint8_t)next_random();
    message.priority = (uint8_t)(next_random() & 7U);
    size_t need, written;
    CHECK(xlink_wire_measure(&message, &need) == XLINK_OK);
    CHECK(need == XLINK_WIRE_HEADER_SIZE + ext + length + XLINK_WIRE_CRC_SIZE);
    CHECK(xlink_wire_encode(&message, packet->data, sizeof(packet->data),
                            &written) == XLINK_OK);
    CHECK(written == need);
    packet->length = written;

    xlink_msg_t view;
    CHECK(xlink_wire_decode(packet->data, written, &view) == XLINK_OK);
    CHECK(view.type == message.type && view.flags == message.flags &&
          view.priority == message.priority && view.hops == message.hops &&
          view.source == message.source &&
          view.destination == message.destination &&
          view.port == message.port && view.sequence == message.sequence &&
          view.session == message.session && view.extensions_len == ext &&
          view.payload_len == length &&
          memcmp(view.extensions, extensions, ext) == 0 &&
          memcmp(view.payload, payload, length) == 0);
    uint8_t copy[PACKET_BYTES + 1U];
    memset(copy, 0xaf, sizeof(copy));
    size_t output_size = 991U;
    CHECK(xlink_wire_encode(&view, copy + 1U, need - 1U, &output_size) ==
          XLINK_NO_SPACE);
    CHECK(output_size == 991U && copy[1] == 0xaf);
    CHECK(xlink_wire_encode(&view, copy + 1U, PACKET_BYTES, &output_size) ==
          XLINK_OK);
    CHECK(output_size == need && memcmp(copy + 1U, packet->data, need) == 0);
    for (size_t n = 0U; n < need; ++n) {
        view.source = 0U;
        CHECK(xlink_wire_decode(copy + 1U, n, &view) != XLINK_OK);
        CHECK(view.source == 0U);
    }
    CHECK(need >= XLINK_WIRE_HEADER_SIZE + XLINK_WIRE_CRC_SIZE &&
          need <= sizeof(packet->data));
    size_t flip = next_random() % need;
    if (flip == XLINK_WIRE_HOPS_OFFSET) {
        flip = 0U;
    }
    copy[1U + flip] ^= (uint8_t)(1U << (next_random() & 7U));
    CHECK(xlink_wire_decode(copy + 1U, need, &view) != XLINK_OK);
    memcpy(copy + 1U, packet->data, need);
    copy[1U + XLINK_WIRE_HOPS_OFFSET] ^= 0x80U;
    CHECK(xlink_wire_decode(copy + 1U, need, &view) == XLINK_OK);
    CHECK(view.hops == (message.hops ^ 0x80U));
}

typedef struct {
    const packet_t* packets;
    size_t count;
    bool reject_once;
} stream_sink_t;

static xlink_status_t record(void* context, uint32_t neighbor,
                             const uint8_t* bytes, size_t size) {
    stream_sink_t* sink = context;
    CHECK(neighbor == 17U && sink->count < 2U);
    const packet_t* p = &sink->packets[sink->count];
    CHECK(size == p->length && memcmp(bytes, p->data, size) == 0);
    if (sink->reject_once) {
        sink->reject_once = false;
        return XLINK_BUSY;
    }
    ++sink->count;
    return XLINK_OK;
}

static void stream_boundaries(const packet_t packets[2],
                              xlink_stream_kind_t kind) {
    uint8_t stream[2U * (PACKET_BYTES + 8U)], work[PACKET_BYTES + 8U];
    size_t size = 0U;
    for (size_t i = 0U; i < 2U; ++i) {
        size_t length;
        CHECK(xlink_stream_encode(kind, packets[i].data, packets[i].length,
                                  stream + size, sizeof(stream) - size,
                                  &length) == XLINK_OK);
        size += length;
    }
    xlink_stream_rx_t input;
    CHECK(xlink_stream_init(&input, kind, work, sizeof(work), PACKET_BYTES) ==
          XLINK_OK);
    stream_sink_t sink = {.packets = packets,
                          .reject_once = (next_random() & 1U) != 0U};
    size_t pos = 0U;
    while (pos < size) {
        size_t count = 1U + next_random() % 67U;
        if (count > size - pos) {
            count = size - pos;
        }
        size_t used = 0U;
        xlink_status_t status = xlink_stream_feed(&input, 17U, stream + pos,
                                                  count, &used, record, &sink);
        CHECK((status == XLINK_OK || status == XLINK_BUSY) && used <= count);
        CHECK(used != 0U || status == XLINK_BUSY);
        pos += used;
    }
    size_t used;
    CHECK(xlink_stream_feed(&input, 17U, NULL, 0U, &used, record, &sink) ==
          XLINK_OK);
    CHECK(sink.count == 2U && used == 0U);
}

typedef struct {
    packet_t packet;
    uint8_t destination;
    bool used;
} flight_t;

typedef struct network network_t;

typedef struct {
    network_t* network;
    unsigned index;
    xlink_runtime_t* runtime;
    xlink_messenger_t* messenger;
    void* network_storage;
    void* message_storage;
    xlink_interface_t interface;
    xlink_route_t route;
} endpoint_t;

struct network {
    endpoint_t endpoints[2];
    flight_t flight[PIPE_SLOTS];
    unsigned tick;
    unsigned drops;
    unsigned duplicates;
    unsigned accepted[CALLS];
    unsigned done[CALLS];
};

typedef struct {
    network_t* network;
    unsigned call;
} waiter_t;

static xlink_status_t send_packet(void* context, uint32_t next_hop,
                                  const uint8_t* bytes, size_t size,
                                  uint8_t priority) {
    endpoint_t* endpoint = context;
    network_t* n = endpoint->network;
    unsigned target = 1U - endpoint->index;
    CHECK(next_hop == target + 1U && size <= PACKET_BYTES && priority <= 7U);
    bool faults = n->tick < 25U;
    if (faults && (n->drops == 0U || next_random() % 5U == 0U)) {
        ++n->drops;
        return XLINK_OK;
    }
    unsigned copies =
        faults && (n->duplicates == 0U || (next_random() & 1U)) ? 2U : 1U;
    unsigned stored = 0U;
    for (size_t i = 0U; i < PIPE_SLOTS && stored < copies; ++i) {
        flight_t* f = &n->flight[i];
        if (!f->used) {
            memcpy(f->packet.data, bytes, size);
            f->packet.length = size;
            f->destination = (uint8_t)target;
            f->used = true;
            ++stored;
        }
    }
    n->duplicates += stored == 2U ? 1U : 0U;
    return stored == 0U ? XLINK_BUSY : XLINK_OK;
}

static xlink_status_t increment(void* context, const xlink_msg_t* req,
                                uint8_t* answer, size_t cap, size_t* written) {
    network_t* n = context;
    CHECK(req->port == 20U && req->payload_len == 1U &&
          req->payload[0] < CALLS && cap >= 1U);
    if (n->tick < 15U && next_random() % 4U == 0U) {
        return XLINK_BUSY;
    }
    unsigned call = req->payload[0];
    CHECK(++n->accepted[call] == 1U);
    answer[0] = (uint8_t)(call ^ 0xa5U);
    *written = 1U;
    return XLINK_OK;
}

static void completed(void* context, xlink_status_t status,
                      const xlink_msg_t* msg) {
    waiter_t* waiter = context;
    CHECK(status == XLINK_OK && msg != NULL && msg->payload_len == 1U &&
          msg->payload[0] == (waiter->call ^ 0xa5U));
    CHECK(++waiter->network->done[waiter->call] == 1U);
}

static void init_endpoint(network_t* n, unsigned index) {
    endpoint_t* e = &n->endpoints[index];
    e->network = n;
    e->index = index;
    e->interface = (xlink_interface_t){.id = 1U,
                                       .max_packet = PACKET_BYTES,
                                       .context = e,
                                       .transmit = send_packet};
    uint16_t remote = (uint16_t)(2U - index);
    e->route = (xlink_route_t){.first = remote,
                               .last = remote,
                               .interface_id = 1U,
                               .next_hop = remote};
    const xlink_queue_class_t queue = {.packet_size = PACKET_BYTES,
                                       .count = 7U};
    xlink_runtime_config_t topology = {.interfaces = &e->interface,
                                       .interface_count = 1U,
                                       .routes = &e->route,
                                       .route_count = 1U,
                                       .node_capacity = 1U,
                                       .queues = &queue,
                                       .queue_class_count = 1U,
                                       .reserved_feedback = 1U,
                                       .queue_lifetime_ms = 500U};
    size_t bytes, alignment;
    CHECK(xlink_runtime_requirements(&topology, &bytes, &alignment) ==
          XLINK_OK);
    e->network_storage = malloc(bytes);
    CHECK(e->network_storage != NULL);
    CHECK(xlink_runtime_init(&topology, e->network_storage, bytes,
                             &e->runtime) == XLINK_OK);
    xlink_messaging_config_t config = {.node = (uint16_t)(index + 1U),
                                       .session = next_random() | 1U,
                                       .emit = xlink_messaging_emit_runtime,
                                       .emit_context = e->runtime,
                                       .max_payload = 16U,
                                       .max_reply = 4U,
                                       .pending_count = CALLS,
                                       .peer_count = 1U,
                                       .history_count = CALLS,
                                       .retry_ms = 9U,
                                       .timeout_ms = 500U,
                                       .history_ms = 650U,
                                       .max_attempts = 42U,
                                       .default_service = increment,
                                       .default_service_context = n};
    CHECK(xlink_messaging_requirements(&config, &bytes, &alignment) ==
          XLINK_OK);
    e->message_storage = malloc(bytes);
    CHECK(e->message_storage != NULL);
    CHECK(xlink_messaging_init(&config, e->message_storage, bytes,
                               &e->messenger) == XLINK_OK);
    xlink_node_config_t node = {.id = config.node,
                                .session = config.session,
                                .context = e->messenger,
                                .receive = xlink_messaging_receive};
    CHECK(xlink_runtime_add_node(e->runtime, &node) == XLINK_OK);
}

static void arrive(network_t* n, size_t index) {
    flight_t* f = &n->flight[index];
    if (!f->used) {
        return;
    }
    endpoint_t* target = &n->endpoints[f->destination];
    xlink_status_t status =
        xlink_runtime_ingress(target->runtime, 1U, 2U - f->destination,
                              f->packet.data, f->packet.length);
    CHECK(status == XLINK_OK || status == XLINK_BUSY);
    f->used = status == XLINK_BUSY;
}

static void network_schedule(void) {
    network_t n = {0};
    init_endpoint(&n, 0U);
    init_endpoint(&n, 1U);
    const uint32_t base = UINT32_MAX - 18U;
    waiter_t waiter[CALLS];
    for (unsigned i = 0U; i < CALLS; ++i) {
        waiter[i] = (waiter_t){.network = &n, .call = i};
        xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
        options.priority = (uint8_t)(next_random() & 7U);
        options.complete = completed;
        options.context = &waiter[i];
        uint8_t payload = (uint8_t)i;
        CHECK(xlink_request_async(n.endpoints[0].messenger, 2U, 20U, &payload,
                                  1U, &options, base, NULL) == XLINK_OK);
    }
    for (n.tick = 0U; n.tick < 150U; ++n.tick) {
        uint32_t now = base + n.tick;
        size_t first = next_random() % PIPE_SLOTS;
        size_t available =
            n.tick < 25U ? 1U + next_random() % PIPE_SLOTS : PIPE_SLOTS;
        for (size_t i = 0U; i < available; ++i) {
            arrive(&n, (first + i) % PIPE_SLOTS);
        }
        unsigned reverse = next_random() & 1U;
        for (unsigned i = 0U; i < 2U; ++i) {
            endpoint_t* e = &n.endpoints[i ^ reverse];
            size_t budget = n.tick < 25U ? next_random() % 6U : 12U, used;
            CHECK(xlink_messaging_poll(e->messenger, now, budget, &used) ==
                  XLINK_OK);
            CHECK(used <= budget);
            xlink_status_t status =
                xlink_runtime_poll(e->runtime, now, budget, &used);
            CHECK((status == XLINK_OK || status == XLINK_NOT_FOUND ||
                   status == XLINK_BUSY) &&
                  used <= budget);
        }
    }
    CHECK(n.drops > 0U && n.duplicates > 0U);
    for (unsigned i = 0U; i < CALLS; ++i) {
        CHECK(n.accepted[i] == 1U && n.done[i] == 1U);
    }
    for (unsigned i = 0U; i < 2U; ++i) {
        endpoint_t* e = &n.endpoints[i];
        CHECK(xlink_runtime_destroy(e->runtime) == XLINK_OK);
        CHECK(xlink_messaging_destroy(e->messenger) == XLINK_OK);
        free(e->network_storage);
        free(e->message_storage);
    }
}

int main(int argc, char** argv) {
    s_seed = UINT32_C(0x6e31b549);
    if (argc > 2) {
        return EXIT_FAILURE;
    }
    if (argc == 2) {
        char* end;
        errno = 0;
        unsigned long seed = strtoul(argv[1], &end, 0);
        if (errno != 0 || *argv[1] == '\0' || *end != '\0' || seed == 0U ||
            seed > UINT32_MAX) {
            return EXIT_FAILURE;
        }
        s_seed = (uint32_t)seed;
    }
    s_random = s_seed;
    for (s_case = 0U; s_case < 512U; ++s_case) {
        packet_t packets[2];
        make_packet(&packets[0]);
        make_packet(&packets[1]);
        stream_boundaries(packets, XLINK_STREAM_COBS);
        stream_boundaries(packets, XLINK_STREAM_LENGTH);
        if (s_case < 64U) {
            network_schedule();
        }
    }
    printf("seed %lu: 1024 packets, 1024 streams, 64 delivery schedules\n",
           (unsigned long)s_seed);
    return EXIT_SUCCESS;
}
