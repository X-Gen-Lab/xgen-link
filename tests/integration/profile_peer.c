/**
 * \file            profile_peer.c
 * \brief           Independently linked peer for bidirectional SDK acceptance
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/config.h>
#include <xlink/executor.h>

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RPC_PORT       0x4567U
#define TELEMETRY_PORT 0x4568U
#define HEARTBEAT_PORT 0x4569U
#define LINK_MTU       96U

enum { PRIMARY, SIBLING, NODE_COUNT };

typedef struct {
    xlink_runtime_t* runtime;
    xlink_messenger_t* endpoints[NODE_COUNT];
    xlink_executor_t executor;
    xlink_messaging_config_t config;
    _Alignas(max_align_t) uint8_t primary_work[2048];
    bool server;
    uint16_t remote;
    uint16_t sibling;
    unsigned calls;
    unsigned completed;
    unsigned received;
    unsigned acknowledged;
    unsigned telemetry;
    unsigned heartbeats;
    uint32_t local_samples;
    xlink_status_t outcome;
} peer_t;

static const uint8_t s_request[] = {0xff, 0x00, 0x80, 0x42, 0x01};
static const uint8_t s_sample = 0x42U;

static xlink_status_t execute(void* context, const xlink_msg_t* msg,
                              uint8_t* reply, size_t capacity, size_t* length) {
    peer_t* peer = context;
    if (!peer->server || msg->type != XLINK_REQUEST || msg->port != RPC_PORT ||
        msg->source != peer->remote || msg->payload_len != sizeof(s_request) ||
        memcmp(msg->payload, s_request, sizeof(s_request)) != 0) {
        return XLINK_INVALID;
    }
    if (capacity < 4U) {
        return XLINK_NO_SPACE;
    }
    ++peer->calls;
    reply[0] = 0x80U;
    reply[1] = (uint8_t)peer->calls;
    reply[2] = (uint8_t)(peer->calls >> 8U);
    reply[3] = 0xffU;
    *length = 4U;
    return XLINK_OK;
}

static void complete(void* context, xlink_status_t status,
                     const xlink_msg_t* reply) {
    peer_t* peer = context;
    ++peer->completed;
    peer->outcome = status;
    if (status == XLINK_OK) {
        if (reply == NULL || reply->type != XLINK_RESPONSE ||
            reply->source != peer->remote || reply->port != RPC_PORT ||
            reply->payload_len != 4U || reply->payload[0] != 0x80U ||
            reply->payload[3] != 0xffU) {
            peer->outcome = XLINK_CORRUPT;
        } else {
            peer->received =
                reply->payload[1] | ((unsigned)reply->payload[2] << 8U);
        }
    }
}

static void confirm(void* context, xlink_status_t status,
                    const xlink_msg_t* reply) {
    peer_t* peer = context;
    peer->outcome = reply == NULL ? status : XLINK_CORRUPT;
    ++peer->acknowledged;
}

static xlink_status_t sample(void* context, const xlink_msg_t* msg,
                             uint32_t now_ms) {
    peer_t* peer = context;
    (void)now_ms;
    if (msg->type != XLINK_DATA || msg->payload_len != 1U ||
        msg->payload[0] != s_sample) {
        return XLINK_CORRUPT;
    }
    if (msg->port == TELEMETRY_PORT && msg->source == peer->remote &&
        msg->destination == peer->config.node) {
        ++peer->telemetry;
    } else if (msg->port == TELEMETRY_PORT &&
               msg->source == peer->config.node &&
               msg->destination == peer->sibling) {
        ++peer->local_samples;
    } else if (msg->port == HEARTBEAT_PORT && msg->source == peer->sibling &&
               msg->destination == peer->sibling &&
               msg->sequence == peer->heartbeats) {
        ++peer->heartbeats;
    } else {
        return XLINK_INVALID;
    }
    return XLINK_OK;
}

static xlink_status_t attach(peer_t* peer, uint32_t session) {
    if (peer->endpoints[PRIMARY] != NULL || session == 0U) {
        return XLINK_INVALID;
    }
    peer->config.session = session;
    xlink_status_t err = xlink_messaging_init(&peer->config, peer->primary_work,
                                              sizeof(peer->primary_work),
                                              &peer->endpoints[PRIMARY]);
    if (err != XLINK_OK) {
        return err;
    }
    const xlink_node_config_t node = {.id = peer->config.node,
                                      .session = session,
                                      .receive = xlink_messaging_receive,
                                      .context = peer->endpoints[PRIMARY]};
    err = xlink_runtime_add_node(peer->runtime, &node);
    if (err != XLINK_OK) {
        (void)xlink_messaging_destroy(peer->endpoints[PRIMARY]);
        peer->endpoints[PRIMARY] = NULL;
        return err;
    }
    return xlink_executor_init(&peer->executor, peer->runtime, peer->endpoints,
                               NODE_COUNT);
}

static xlink_status_t detach(peer_t* peer) {
    xlink_status_t err =
        xlink_runtime_remove_node(peer->runtime, peer->config.node);
    if (err == XLINK_OK) {
        err = xlink_executor_init(&peer->executor, peer->runtime,
                                  &peer->endpoints[SIBLING], 1U);
    }
    if (err == XLINK_OK) {
        err = xlink_messaging_destroy(peer->endpoints[PRIMARY]);
    }
    if (err == XLINK_OK) {
        peer->endpoints[PRIMARY] = NULL;
    }
    return err;
}

/* Consume real identities by delivering each sample to a local endpoint.
 * Only the last few samples of each session cross the subprocess pipe. */
static xlink_status_t fill(peer_t* peer, uint32_t now, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        xlink_status_t err = xlink_messaging_send(
            peer->endpoints[PRIMARY], peer->sibling, TELEMETRY_PORT, &s_sample,
            sizeof(s_sample), NULL, now, NULL);
        if (err != XLINK_OK) {
            return err;
        }
        size_t used;
        err = xlink_runtime_poll(peer->runtime, now, 1U, &used);
        if (err != XLINK_OK || used != 1U) {
            return err != XLINK_OK ? err : XLINK_IO;
        }
    }
    return XLINK_OK;
}

static xlink_status_t outbound(void* context, uint32_t next_hop,
                               const uint8_t* packet, size_t size,
                               uint8_t priority) {
    const peer_t* peer = context;
    if (next_hop != peer->remote || size > LINK_MTU || priority > 7U) {
        return XLINK_INVALID;
    }
    fputs("F ", stdout);
    for (size_t i = 0; i < size; ++i) {
        printf("%02x", (unsigned)packet[i]);
    }
    return putchar('\n') != EOF ? XLINK_OK : XLINK_IO;
}

static int nibble(char digit) {
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f') {
        return digit - 'a' + 10;
    }
    return -1;
}

static xlink_status_t incoming(peer_t* peer, const char* hex) {
    uint8_t bytes[LINK_MTU];
    size_t digits = strlen(hex);
    if (digits == 0 || digits > sizeof(bytes) * 2 || (digits & 1U) != 0U) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < digits / 2U; ++i) {
        int high = nibble(hex[i * 2U]);
        int low = nibble(hex[i * 2U + 1U]);
        if (high < 0 || low < 0) {
            return XLINK_INVALID;
        }
        bytes[i] = (uint8_t)((unsigned)high * 16U + (unsigned)low);
    }
    return xlink_runtime_ingress(peer->runtime, 1U, peer->remote, bytes,
                                 digits / 2U);
}

static bool parse_u32(const char* input, char** end, uint32_t* out) {
    errno = 0;
    uintmax_t value = strtoumax(input, end, 10);
    if (*input < '0' || *input > '9' || errno || value > UINT32_MAX) {
        return false;
    }
    *out = (uint32_t)value;
    return true;
}

static xlink_status_t step(peer_t* peer, char* command) {
    size_t bytes = strcspn(command, "\r\n");
    command[bytes] = '\0';
    if (bytes < 3U || command[1] != ' ') {
        return XLINK_INVALID;
    }
    uint32_t now, argument = 0U;
    char* end;
    if (!parse_u32(command + 2, &end, &now)) {
        return XLINK_INVALID;
    }
    if (command[0] == 'R') {
        if (*end != ' ') {
            return XLINK_INVALID;
        }
    } else if (command[0] == 'A' || command[0] == 'B' || command[0] == 'F') {
        if (*end != ' ' || !parse_u32(end + 1, &end, &argument) || *end != 0) {
            return XLINK_INVALID;
        }
    } else if (*end != 0) {
        return XLINK_INVALID;
    }
    size_t used = 0;
    xlink_status_t err = xlink_runtime_poll(peer->runtime, now, 0, &used);
    if (err != XLINK_OK) {
        return err;
    }
    switch (command[0]) {
        case 'R':
            err = incoming(peer, end + 1);
            break;
        case 'S': {
            if (peer->server) {
                return XLINK_INVALID;
            }
            xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
            options.complete = complete;
            options.context = peer;
            err = xlink_request_async(peer->endpoints[PRIMARY], peer->remote,
                                      RPC_PORT, s_request, sizeof(s_request),
                                      &options, now, NULL);
            break;
        }
        case 'D':
        case 'K': {
            xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
            if (command[0] == 'K') {
                options.reliable = true;
                options.complete = confirm;
                options.context = peer;
            }
            err = xlink_messaging_send(peer->endpoints[PRIMARY], peer->remote,
                                       TELEMETRY_PORT, &s_sample,
                                       sizeof(s_sample), &options, now, NULL);
            break;
        }
        case 'F':
            err = fill(peer, now, argument);
            break;
        case 'H':
            /* Leave work queued so removal of the other node is observable. */
            return xlink_messaging_send(peer->endpoints[SIBLING], peer->sibling,
                                        HEARTBEAT_PORT, &s_sample,
                                        sizeof(s_sample), NULL, now, NULL);
        case 'X':
            err = detach(peer);
            break;
        case 'A':
            err = attach(peer, argument);
            break;
        case 'B':
            err = xlink_messaging_bind_peer(peer->endpoints[PRIMARY],
                                            peer->remote, argument);
            break;
        case 'T':
            break;
        default:
            return XLINK_INVALID;
    }
    return err == XLINK_OK
               ? xlink_executor_step(&peer->executor, now, 16U, &used)
               : err;
}

int main(int argc, char** argv) {
    if (argc != 2 || (strcmp(argv[1], "server") && strcmp(argv[1], "client"))) {
        return EXIT_FAILURE;
    }
    peer_t peer = {.server = strcmp(argv[1], "server") == 0};
    peer.remote = peer.server ? 1U : 2U;
    const uint16_t local = peer.server ? 2U : 1U;
    peer.sibling = local + 10U;
    const uint32_t session =
        peer.server ? UINT32_C(0x11223344) : UINT32_C(0x22334455);
    const xlink_queue_class_t queue = {.count = 4, .packet_size = LINK_MTU};
    const xlink_interface_t iface = {.id = 1,
                                     .max_packet = LINK_MTU,
                                     .transmit = outbound,
                                     .context = &peer};
    const xlink_route_t route = {.first = peer.remote,
                                 .last = peer.remote,
                                 .interface_id = 1,
                                 .next_hop = peer.remote};
    xlink_runtime_config_t net = {.node_capacity = NODE_COUNT,
                                  .interfaces = &iface,
                                  .interface_count = 1,
                                  .queues = &queue,
                                  .queue_class_count = 1,
                                  .routes = &route,
                                  .route_count = 1,
                                  .reserved_feedback = 1};
    size_t size, alignment;
    /* Exercise the linked library's actual profile before using its role. */
    net.forward = true;
    xlink_status_t probe = xlink_runtime_requirements(&net, &size, &alignment);
    if (probe != (XLINK_HAS_ROUTING ? XLINK_OK : XLINK_UNSUPPORTED)) {
        return EXIT_FAILURE;
    }
    net.forward = false;
    _Alignas(max_align_t) uint8_t runtime_work[2048];
    _Alignas(max_align_t) uint8_t sibling_work[512];
    if (xlink_runtime_init(&net, runtime_work, sizeof(runtime_work),
                           &peer.runtime) != XLINK_OK) {
        return EXIT_FAILURE;
    }
    const xlink_service_entry_t service = {
        .port = RPC_PORT, .handle = execute, .context = &peer};
    const xlink_subscription_t telemetry = {.source = peer.remote,
                                            .port = TELEMETRY_PORT,
                                            .type = XLINK_DATA,
                                            .latest_only = true,
                                            .receive = sample,
                                            .context = &peer};
    peer.config = (xlink_messaging_config_t){
        .node = local,
        .emit = xlink_messaging_emit_runtime,
        .emit_context = peer.runtime,
        .max_payload = 40,
        .max_reply = 16,
        .pending_count = XLINK_PROFILE_LEVEL == 0 ? 1 : 4,
        .history_count = XLINK_PROFILE_LEVEL == 0 ? 1 : 4,
        .peer_count = 1,
        .retry_ms = 20,
        .timeout_ms = 400,
        .history_ms = 1000,
        .max_attempts = 3,
        .stop_and_wait = true,
        .services = &service,
        .service_count = 1,
        .subscriptions = &telemetry,
        .subscription_count = 1};
    const xlink_messaging_config_t sibling = {.node = peer.sibling,
                                              .session = 1U,
                                              .emit =
                                                  xlink_messaging_emit_runtime,
                                              .emit_context = peer.runtime,
                                              .max_payload = 1U,
                                              .on_message = sample,
                                              .message_context = &peer};
    if (xlink_messaging_init(&sibling, sibling_work, sizeof(sibling_work),
                             &peer.endpoints[SIBLING]) != XLINK_OK) {
        return EXIT_FAILURE;
    }
    const xlink_node_config_t node = {.id = sibling.node,
                                      .session = sibling.session,
                                      .receive = xlink_messaging_receive,
                                      .context = peer.endpoints[SIBLING]};
    if (xlink_runtime_add_node(peer.runtime, &node) != XLINK_OK ||
        attach(&peer, session) != XLINK_OK) {
        return EXIT_FAILURE;
    }
    printf("READY %s %s %d %" PRIu32 "\n", XLINK_PROFILE_NAME, argv[1],
           XLINK_HAS_ROUTING, session);
    fflush(stdout);
    char command[2 * LINK_MTU + 40];
    while (fgets(command, sizeof(command), stdin) != NULL) {
        if (!strcmp(command, "Q\n") || !strcmp(command, "Q\r\n")) {
            break;
        }
        xlink_status_t err = step(&peer, command);
        uint32_t remaining = UINT32_MAX;
        if (peer.endpoints[PRIMARY] != NULL &&
            xlink_messaging_remaining_sequences(peer.endpoints[PRIMARY],
                                                &remaining) != XLINK_OK) {
            return EXIT_FAILURE;
        }
        printf("S %d %u %u %u %d %" PRIu32 " %u %u %u %" PRIu32 "\n", (int)err,
               peer.calls, peer.completed, peer.received, (int)peer.outcome,
               remaining, peer.acknowledged, peer.telemetry, peer.heartbeats,
               peer.local_samples);
        fflush(stdout);
    }
    if (xlink_runtime_destroy(peer.runtime) != XLINK_OK ||
        (peer.endpoints[PRIMARY] != NULL &&
         xlink_messaging_destroy(peer.endpoints[PRIMARY]) != XLINK_OK) ||
        xlink_messaging_destroy(peer.endpoints[SIBLING]) != XLINK_OK) {
        return EXIT_FAILURE;
    }
    return ferror(stdin) || ferror(stdout) ? EXIT_FAILURE : EXIT_SUCCESS;
}
