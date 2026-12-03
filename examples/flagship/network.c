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
#if XLINK_HAS_SOCKETCAN
#include "network_linux.h"
#endif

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
    unsigned lost, expired;
    uint32_t admitted_at;
    bool can;
    bool disconnected;
#if XLINK_HAS_SOCKETCAN
    network_can_socket_t* socketcan;
    xlink_posix_t* tty;
#endif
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
    port_t ports[3];
    xlink_interface_t interfaces[3];
    xlink_messenger_t* engines[2];
    xlink_executor_t executor;
    size_t node_count, port_count;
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
#if XLINK_HAS_SOCKETCAN
    if (sender->socketcan != NULL) {
        xlink_status_t status =
            xlink_socketcan_write(&sender->socketcan->fd, frame);
        if (status == XLINK_OK) {
            ++sender->frames;
        }
        return status;
    }
#endif
    port_t* receiver = sender->opposite;
    ++sender->frames;
    if (sender->disconnected) {
        /* The controller took the frame before the owner learned of the loss.
         */
        ++sender->lost;
        return XLINK_OK;
    }
    return xlink_can_input(&receiver->can_rx, receiver->device->now, frame,
                           ingest, receiver);
}

static xlink_status_t submit(void* context, uint32_t hop, const uint8_t* bytes,
                             size_t size, uint8_t priority) {
    port_t* port = context;
    if (port->can) {
        return xlink_can_send(&port->can_tx, hop, bytes, size, priority);
    }
#if XLINK_HAS_SOCKETCAN
    if (port->tty != NULL) {
        xlink_status_t status =
            xlink_posix_send(port->tty, hop, bytes, size, priority);
        if (status == XLINK_OK) {
            ++port->frames;
        }
        return status;
    }
#endif
    if (port->serial_size != 0) {
        return XLINK_BUSY;
    }
    xlink_status_t result =
        xlink_stream_encode(XLINK_STREAM_COBS, bytes, size, port->tx,
                            sizeof(port->tx), &port->serial_size);
    if (result == XLINK_OK) {
        port->serial_offset = 0;
        port->admitted_at = port->device->now;
        ++port->frames;
    }
    return result;
}

static xlink_status_t serial_step(port_t* sender) {
#if XLINK_HAS_SOCKETCAN
    if (sender->tty != NULL) {
        return network_linux_serial_step(sender->tty, ingest, sender);
    }
#endif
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

#if XLINK_HAS_SOCKETCAN
static bool attach_linux(network_linux_t* bench, device_t devices[3]) {
    port_t* serial[] = {&devices[1].ports[1], &devices[2].ports[0]};
    for (size_t i = 0; i < 2; ++i) {
        devices[i].ports[0].socketcan = &bench->can[i];
        port_t* p = serial[i];
        p->tty = &bench->serial[i];
        if (xlink_posix_init(p->tty, bench->tty[i], XLINK_POSIX_SERIAL,
                             p->opposite->station,
                             p->device->interfaces[p->id].max_packet, p->rx,
                             sizeof(p->rx), p->tx, sizeof(p->tx)) != XLINK_OK) {
            return false;
        }
    }
    return true;
}
#endif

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
    device->port_count = ports;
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
    const device_t* owner;
    uint16_t expected;
    unsigned calls;
    uint32_t at;
    xlink_status_t result;
} observation_t;

static void completed(void* context, xlink_status_t result,
                      const xlink_msg_t* response) {
    observation_t* seen = context;
    ++seen->calls;
    seen->at = seen->owner->now;
    seen->result = result;
    if (result == XLINK_OK &&
        (response == NULL || response->source != seen->expected ||
         response->payload_len != XLINK_INFO_SIZE ||
         response->payload[16] != seen->expected)) {
        seen->result = XLINK_CORRUPT;
    }
}

static bool query(endpoint_t* source, observation_t* observation,
                  bool protected, uint32_t now) {
    xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
    options.secure = protected;
    options.complete = completed;
    options.context = observation;
    return xlink_request_async(source->engine, observation->expected,
                               XLINK_PORT_DEVICE_INFO, NULL, 0, &options, now,
                               NULL) == XLINK_OK;
}

static xlink_status_t step(device_t devices[3], uint32_t now) {
    xlink_status_t first = XLINK_OK;
    for (unsigned i = 0; i < 3; ++i) {
        size_t used;
        devices[i].now = now;
        xlink_status_t status =
            xlink_executor_step(&devices[i].executor, now, 8, &used);
        if (first == XLINK_OK && status != XLINK_OK && status != XLINK_BUSY) {
            first = status;
        }
    }
    for (unsigned i = 0; i < 3; ++i) {
        for (size_t n = 0; n < devices[i].port_count; ++n) {
            port_t* port = &devices[i].ports[n];
            xlink_status_t status;
            if (port->can) {
                status = xlink_can_maintain(&port->can_rx, now, ingest, port);
                if (status == XLINK_TIMEOUT) {
                    ++port->expired;
                } else if (status != XLINK_OK && status != XLINK_BUSY) {
                    return status;
                }
#if XLINK_HAS_SOCKETCAN
                if (port->socketcan != NULL) {
                    status = network_linux_can_read(
                        port->socketcan, &port->can_rx, now, ingest, port);
                    if (status != XLINK_OK && status != XLINK_BUSY) {
                        return status;
                    }
                }
#endif
                status = xlink_can_flush(&port->can_tx, 4);
            } else {
                status = serial_step(port);
            }
            if (status != XLINK_OK && status != XLINK_BUSY) {
                return status;
            }
        }
    }
    return first;
}

static bool settled(const observation_t* observation, xlink_status_t result) {
    return observation->calls == 1 && observation->result == result;
}

static bool run_queries(device_t d[3], endpoint_t e[3], observation_t seen[3],
                        bool protected) {
#if XLINK_HAS_SOCKETCAN
    network_can_socket_t* host = d[0].ports[0].socketcan;
    uint32_t start = 0;
    if (host != NULL && !network_linux_clock(&start)) {
        return false;
    }
#endif
    if (!query(&e[0], &seen[0], protected, 0) ||
        !query(&e[1], &seen[1], protected, 0)) {
        return false;
    }
    for (uint32_t t = 0; t < 1100 && (!seen[0].calls || !seen[1].calls);) {
        if (step(d, t) != XLINK_OK) {
            return false;
        }
#if XLINK_HAS_SOCKETCAN
        if (host != NULL) {
            if (!network_linux_tick(start, &t)) {
                return false;
            }
            continue;
        }
#endif
        ++t;
    }
    unsigned can_frames = d[0].ports[0].frames + d[1].ports[0].frames;
    unsigned serial_packets = d[1].ports[1].frames + d[2].ports[0].frames;
    printf("remote=%u local=%u CAN frames=%u serial packets=%u\n",
           settled(&seen[0], XLINK_OK) ? 1U : 0U,
           settled(&seen[1], XLINK_OK) ? 1U : 0U, can_frames, serial_packets);
#if XLINK_HAS_SOCKETCAN
    if (host != NULL) {
        unsigned router_rx = d[1].ports[0].socketcan->received;
        printf("vcan host_rx=%u router_rx=%u PTY router_tx=%u leaf_tx=%u\n",
               host->received, router_rx, d[1].ports[1].frames,
               d[2].ports[0].frames);
        if (host->received != d[1].ports[0].frames ||
            router_rx != d[0].ports[0].frames || !host->received ||
            !router_rx || d[1].ports[1].frames != 1 ||
            d[2].ports[0].frames != 1) {
            return false;
        }
    }
#endif
    return settled(&seen[0], XLINK_OK) && settled(&seen[1], XLINK_OK) &&
           can_frames > 1 && serial_packets == 2;
}

static bool report_can(device_t d[3], bool up) {
    return xlink_runtime_interface_set_up(d[0].runtime, 0, up) == XLINK_OK &&
           xlink_runtime_interface_set_up(d[1].runtime, 0, up) == XLINK_OK;
}

static bool run_outage(device_t d[3], endpoint_t e[3], observation_t seen[3],
                       bool backup) {
    enum { loss = 1, report = 4, restore = 400 };

    port_t* host_can = &d[0].ports[0];
    port_t* router_can = &d[1].ports[0];
    unsigned host_before_restore = 0, router_before_restore = 0;
    if (!query(&e[0], &seen[0], false, 0)) {
        return false;
    }
    for (uint32_t t = 0; t < restore + 1000; ++t) {
        if (t == loss) {
            /* Four of the five request frames reached the router at tick zero.
             */
            if (host_can->frames != 4) {
                return false;
            }
            host_can->disconnected = router_can->disconnected = true;
        }
        if (t == report &&
            (!report_can(d, false) || !query(&e[1], &seen[1], false, t))) {
            return false;
        }
        if (t == restore) {
            if (!settled(&seen[0], backup ? XLINK_OK : XLINK_NOT_FOUND) ||
                !settled(&seen[1], XLINK_OK) || seen[1].at >= seen[0].at ||
                host_can->lost != 1 || router_can->expired != 1 ||
                (backup &&
                 (d[0].ports[1].frames != 1 || d[1].ports[2].frames != 1))) {
                return false;
            }
            host_before_restore = host_can->frames;
            router_before_restore = router_can->frames;
            host_can->disconnected = router_can->disconnected = false;
            if (!report_can(d, true) || !query(&e[0], &seen[2], false, t)) {
                return false;
            }
        }
        xlink_status_t status = step(d, t);
        /* A retry on the single disconnected route settles with NOT_FOUND. */
        if (status != XLINK_OK &&
            !(status == XLINK_NOT_FOUND && !backup &&
              settled(&seen[0], XLINK_NOT_FOUND) && seen[0].at == t)) {
            return false;
        }
        if (seen[2].calls != 0) {
            break;
        }
    }
    if (!settled(&seen[2], XLINK_OK) ||
        host_can->frames <= host_before_restore ||
        router_can->frames <= router_before_restore || seen[0].calls != 1 ||
        seen[1].calls != 1 ||
        (backup && (d[0].ports[1].frames != 1 || d[1].ports[2].frames != 1))) {
        return false;
    }
    printf("CAN loss=%u report=%u local=%u ", loss, report,
           (unsigned)seen[1].at);
    if (backup) {
        printf("alternate_tx=%u rpc=%u ", (unsigned)d[0].ports[1].admitted_at,
               (unsigned)seen[0].at);
    } else {
        printf("no_route=%u ", (unsigned)seen[0].at);
    }
    printf("restore=%u restored_rpc=%u (model ms)\n", restore,
           (unsigned)seen[2].at);
    return true;
}

int main(int argc, char** argv) {
    bool protected = argc == 2 && strcmp(argv[1], "--secure") == 0;
    bool backup = argc == 2 && strcmp(argv[1], "--failover") == 0;
    bool outage = backup || (argc == 2 && strcmp(argv[1], "--outage") == 0);
    const char* vcan = NULL;
#if XLINK_HAS_SOCKETCAN
    if (argc == 3 && strcmp(argv[1], "--linux") == 0) {
        vcan = argv[2];
    }
#endif
    if (argc != 1 && !protected && !outage && vcan == NULL) {
        fputs("usage: xlink_network [--secure|--outage|--failover"
#if XLINK_HAS_SOCKETCAN
              "|--linux VCAN"
#endif
              "]\n",
              stderr);
        return 2;
    }
    device_t d[3] = {0};
    endpoint_t e[3] = {0};
    observation_t seen[] = {{.owner = &d[0], .expected = 10},
                            {.owner = &d[2], .expected = 11},
                            {.owner = &d[0], .expected = 10}};
    const xlink_route_t to_leaf[] = {{10, 11, 0, 1, 2}, {10, 11, 1, 2, 2}};
    const xlink_route_t transit[] = {
        {1, 1, 0, 1, 1}, {10, 11, 1, 1, 3}, {1, 1, 2, 2, 1}};
    const xlink_route_t to_host[] = {{1, 1, 0, 1, 2}};
    bool ok = port_init(&d[0], 0, 1, true, &d[1].ports[0]) &&
              port_init(&d[1], 0, 2, true, &d[0].ports[0]) &&
              port_init(&d[1], 1, 2, false, &d[2].ports[0]) &&
              port_init(&d[2], 0, 3, false, &d[1].ports[1]);
    if (ok && backup) {
        ok = port_init(&d[0], 1, 1, false, &d[1].ports[2]) &&
             port_init(&d[1], 2, 2, false, &d[0].ports[1]);
    }
    ok =
        ok &&
        device_init(&d[0], backup ? 2 : 1, 1, false, to_leaf, backup ? 2 : 1) &&
        device_init(&d[1], backup ? 3 : 2, 0, true, transit, backup ? 3 : 2) &&
        device_init(&d[2], 1, 2, false, to_host, 1) &&
        add_endpoint(&d[0], &e[0], 1, protected) &&
        add_endpoint(&d[2], &e[1], 10, protected) &&
        add_endpoint(&d[2], &e[2], 11, protected);
    for (unsigned i = 0; i < 3 && ok; ++i) {
        ok = xlink_executor_init(&d[i].executor, d[i].runtime, d[i].engines,
                                 d[i].node_count) == XLINK_OK;
    }
#if XLINK_HAS_SOCKETCAN
    network_linux_t bench;
    bool opened = ok && vcan != NULL && network_linux_open(&bench, vcan);
    if (vcan != NULL) {
        ok = opened && attach_linux(&bench, d);
    }
#endif
    if (ok) {
        ok = outage ? run_outage(d, e, seen, backup)
                    : run_queries(d, e, seen, protected);
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (d[i].runtime != NULL) {
            xlink_runtime_destroy(d[i].runtime);
        }
        free(d[i].storage);
    }
    /* The two leaf messengers share one runtime. Detach all node callbacks
     * before releasing any messenger or security context. */
    for (unsigned i = 0; i < 3; ++i) {
        if (e[i].engine != NULL) {
            xlink_messaging_destroy(e[i].engine);
        }
#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
        if (protected) {
            xlink_security_deinit(&e[i].security);
        }
#endif
        free(e[i].storage);
    }
#if XLINK_HAS_SOCKETCAN
    if (opened) {
        network_linux_close(&bench);
    }
#endif
    return ok ? 0 : 1;
}
