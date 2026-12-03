/**
 * \file            network.c
 * \brief           An addressed RPC across classic CAN, a router and serial
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/security.h>
#include <xlink/services.h>
#include <xlink/xlink.h>

typedef struct device device_t;
typedef struct port port_t;

struct port {
    port_t* opposite;
    device_t* device;
    xlink_can_tx_t can_tx;
    xlink_can_rx_t can_rx;
    xlink_reassembly_slot_t slot;
    xlink_stream_rx_t serial;
    uint8_t rx[192];
    uint8_t tx[192];
    uint16_t station;
    uint8_t id;
    size_t serial_size, serial_offset;
    unsigned frames;
    bool can;
};

typedef struct {
    void* storage;
    xlink_messenger_t* engine;
    xlink_device_info_t info;
    xlink_services_t services;
#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
    xlink_security_t security;
    xlink_security_state_t states[2];
    xlink_security_peer_t peers[2];
    uint8_t tx[192], rx[192];
#endif
} endpoint_t;

struct device {
    xlink_runtime_t* runtime;
    void* storage;
    port_t ports[2];
    xlink_interface_t interfaces[2];
    xlink_messenger_t* engines[2];
    xlink_executor_t executor;
    size_t node_count;
    uint32_t now;
};

static xlink_status_t ingest(void* context, uint32_t hop, const uint8_t* bytes,
                             size_t size) {
    port_t* port = context;
    return xlink_runtime_ingress(port->device->runtime, port->id, hop, bytes,
                                 size);
}

static xlink_status_t can_write(void* context, const xlink_can_frame_t* frame) {
    port_t* sender = context;
    port_t* receiver = sender->opposite;
    ++sender->frames;
    return xlink_can_input(&receiver->can_rx, receiver->device->now, frame,
                           ingest, receiver);
}

static xlink_status_t submit(void* context, uint32_t hop, const uint8_t* bytes,
                             size_t size, uint8_t priority) {
    port_t* port = context;
    if (port->can) {
        return xlink_can_send(&port->can_tx, hop, bytes, size, priority);
    }
    if (port->serial_size != 0) {
        return XLINK_BUSY;
    }
    xlink_status_t result =
        xlink_stream_encode(XLINK_STREAM_COBS, bytes, size, port->tx,
                            sizeof(port->tx), &port->serial_size);
    if (result == XLINK_OK) {
        port->serial_offset = 0;
        ++port->frames;
    }
    return result;
}

static xlink_status_t serial_step(port_t* sender) {
    size_t left = sender->serial_size - sender->serial_offset;
    size_t amount = left < 3 ? left : 3;
    size_t consumed = 0;
    xlink_status_t status =
        xlink_stream_feed(&sender->opposite->serial, sender->station,
                          sender->tx + sender->serial_offset, amount, &consumed,
                          ingest, sender->opposite);
    sender->serial_offset += consumed;
    if (sender->serial_offset == sender->serial_size) {
        sender->serial_size = 0;
        sender->serial_offset = 0;
    }
    return status;
}

static bool port_init(device_t* device, uint8_t id, uint16_t station, bool can,
                      port_t* opposite) {
    port_t* p = &device->ports[id];
    *p = (port_t){.device = device,
                  .id = id,
                  .station = station,
                  .can = can,
                  .opposite = opposite};
    device->interfaces[id] = (xlink_interface_t){
        .id = id, .max_packet = 144, .transmit = submit, .context = p};
    if (can) {
        return xlink_can_tx_init(&p->can_tx, station, 1, 8, p->tx,
                                 sizeof(p->tx), can_write, p) == XLINK_OK &&
               xlink_can_rx_init(&p->can_rx, station, 1, 8, 144, &p->slot, 1,
                                 p->rx, sizeof(p->rx), 90) == XLINK_OK;
    }
    return xlink_stream_init(&p->serial, XLINK_STREAM_COBS, p->rx,
                             sizeof(p->rx), 144) == XLINK_OK;
}

static bool device_init(device_t* device, size_t ports, size_t nodes,
                        bool router, const xlink_route_t* routes,
                        size_t count) {
    const xlink_queue_class_t queues[] = {{.packet_size = 144, .count = 6}};
    const xlink_runtime_config_t c = {.interfaces = device->interfaces,
                                      .interface_count = ports,
                                      .node_capacity = nodes,
                                      .routes = routes,
                                      .route_count = count,
                                      .forward = router,
                                      .queues = queues,
                                      .queue_class_count = 1};
    size_t bytes, alignment;
    if (xlink_runtime_requirements(&c, &bytes, &alignment) != XLINK_OK) {
        return false;
    }
    device->storage = malloc(bytes);
    return device->storage != NULL &&
           xlink_runtime_init(&c, device->storage, bytes, &device->runtime) ==
               XLINK_OK;
}

static bool add_endpoint(device_t* device, endpoint_t* endpoint, uint16_t id,
                         bool protected) {
    endpoint->info = (xlink_device_info_t){.device_uid = {1},
                                           .instance_id = id,
                                           .protocol_major = 1,
                                           .heartbeat_ms = 500,
                                           .max_payload = 48,
                                           .max_transactions = 2,
                                           .roles = 1,
                                           .firmware_version = 7};
    endpoint->services.info = &endpoint->info;
    const xlink_messaging_config_t mc = {
        .node = id,
        .session = id,
        .emit = xlink_messaging_emit_runtime,
        .emit_context = device->runtime,
        .history_count = 4,
        .pending_count = 2,
        .peer_count = 3,
        .max_payload = 48,
        .max_reply = 48,
        .retry_ms = 200,
        .timeout_ms = 1000,
        .max_attempts = 3,
        .history_ms = 2000,
        .default_service = xlink_services_dispatch,
        .default_service_context = &endpoint->services};
    size_t bytes, alignment;
    if (xlink_messaging_requirements(&mc, &bytes, &alignment) != XLINK_OK) {
        return false;
    }
    endpoint->storage = malloc(bytes);
    if (endpoint->storage == NULL ||
        xlink_messaging_init(&mc, endpoint->storage, bytes,
                             &endpoint->engine) != XLINK_OK) {
        return false;
    }
    xlink_node_config_t node = {.id = id,
                                .session = id,
                                .receive = xlink_messaging_receive,
                                .context = endpoint->engine};
#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
    if (protected) {
        /* Fixed interoperability fixture keys. Product provisioning owns
         * freshness. */
        static const xlink_openssl_key_t key = {.id = 5, .bytes = {0x51, 0x73}};
        static const xlink_openssl_keyring_t keys = {.keys = &key, .count = 1};
        const uint16_t ids[] = {1, 10, 11};
        size_t count = 0;
        for (unsigned i = 0; i < 3; ++i) {
            uint16_t remote = ids[i];
            if (remote != id) {
                endpoint->peers[count++] = (xlink_security_peer_t){
                    .node = remote,
                    .session = remote,
                    .tx_key = 5,
                    .rx_key = 5,
                    .tx_prefix = ((uint32_t)id << 16) | remote,
                    .rx_prefix = ((uint32_t)remote << 16) | id};
            }
        }
        xlink_security_config_t sc = {.node = id,
                                      .session = id,
                                      .peers = endpoint->peers,
                                      .peer_count = count,
                                      .state = endpoint->states,
                                      .tx_storage = endpoint->tx,
                                      .tx_size = sizeof(endpoint->tx),
                                      .rx_storage = endpoint->rx,
                                      .rx_size = sizeof(endpoint->rx),
                                      .ops = &xlink_openssl_chacha20_poly1305,
                                      .provider = &keys};
        if (xlink_security_init(&endpoint->security, &sc) != XLINK_OK) {
            return false;
        }
        node.require_security = true;
        node.seal = xlink_security_seal;
        node.open = xlink_security_open;
        node.security_context = &endpoint->security;
    }
#else
    if (protected) {
        return false;
    }
#endif
    device->engines[device->node_count++] = endpoint->engine;
    return xlink_runtime_add_node(device->runtime, &node) == XLINK_OK;
}

typedef struct {
    unsigned ok;
    uint16_t expected;
} observation_t;

static void completed(void* context, xlink_status_t result,
                      const xlink_msg_t* response) {
    observation_t* seen = context;
    if (result == XLINK_OK && response != NULL &&
        response->source == seen->expected &&
        response->payload_len == XLINK_INFO_SIZE &&
        response->payload[16] == seen->expected) {
        ++seen->ok;
    }
}

int main(int argc, char** argv) {
    bool protected = argc == 2 && strcmp(argv[1], "--secure") == 0;
    device_t d[3] = {0};
    endpoint_t e[3] = {0};
    const xlink_route_t to_leaf[] = {{10, 11, 0, 1, 2}};
    const xlink_route_t transit[] = {{1, 1, 0, 1, 1}, {10, 11, 1, 1, 3}};
    const xlink_route_t to_host[] = {{1, 1, 0, 1, 2}};
    bool ok = port_init(&d[0], 0, 1, true, &d[1].ports[0]) &&
              port_init(&d[1], 0, 2, true, &d[0].ports[0]) &&
              port_init(&d[1], 1, 2, false, &d[2].ports[0]) &&
              port_init(&d[2], 0, 3, false, &d[1].ports[1]) &&
              device_init(&d[0], 1, 1, false, to_leaf, 1) &&
              device_init(&d[1], 2, 0, true, transit, 2) &&
              device_init(&d[2], 1, 2, false, to_host, 1) &&
              add_endpoint(&d[0], &e[0], 1, protected) &&
              add_endpoint(&d[2], &e[1], 10, protected) &&
              add_endpoint(&d[2], &e[2], 11, protected);
    for (unsigned i = 0; i < 3 && ok; ++i) {
        ok = xlink_executor_init(&d[i].executor, d[i].runtime, d[i].engines,
                                 d[i].node_count) == XLINK_OK;
    }
    observation_t remote = {.expected = 10}, local = {.expected = 11};
    xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
    options.secure = protected;
    options.complete = completed;
    options.context = &remote;
    if (ok) {
        ok = xlink_request_async(e[0].engine, 10, XLINK_PORT_DEVICE_INFO, NULL,
                                 0, &options, 0, NULL) == XLINK_OK;
    }
    options.context = &local;
    if (ok) {
        ok = xlink_request_async(e[1].engine, 11, XLINK_PORT_DEVICE_INFO, NULL,
                                 0, &options, 0, NULL) == XLINK_OK;
    }
    for (uint32_t t = 0; ok && t < 1100 && (!remote.ok || !local.ok); ++t) {
        for (unsigned i = 0; i < 3; ++i) {
            size_t used;
            d[i].now = t;
            xlink_status_t result =
                xlink_executor_step(&d[i].executor, t, 8, &used);
            ok = ok && (result == XLINK_OK || result == XLINK_BUSY);
        }
        xlink_status_t forward = serial_step(&d[1].ports[1]);
        xlink_status_t reverse = serial_step(&d[2].ports[0]);
        ok = ok && (forward == XLINK_OK || forward == XLINK_BUSY) &&
             (reverse == XLINK_OK || reverse == XLINK_BUSY);
        for (unsigned i = 0; i < 2; ++i) {
            xlink_status_t result = xlink_can_flush(&d[i].ports[0].can_tx, 4);
            ok = ok && (result == XLINK_OK || result == XLINK_BUSY);
        }
    }
    ok = ok && remote.ok == 1 && local.ok == 1 && d[0].ports[0].frames > 1 &&
         d[2].ports[0].frames > 0;
    printf("remote=%u local=%u CAN frames=%u serial packets=%u\n", remote.ok,
           local.ok, d[0].ports[0].frames + d[1].ports[0].frames,
           d[1].ports[1].frames + d[2].ports[0].frames);
    for (unsigned i = 0; i < 3; ++i) {
        if (d[i].runtime != NULL) {
            xlink_runtime_destroy(d[i].runtime);
        }
        if (e[i].engine != NULL) {
            xlink_messaging_destroy(e[i].engine);
        }
#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
        if (protected) {
            xlink_security_deinit(&e[i].security);
        }
#endif
        free(d[i].storage);
        free(e[i].storage);
    }
    return ok ? 0 : 1;
}
