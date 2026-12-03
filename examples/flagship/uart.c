/**
 * \file            uart.c
 * \brief           Device-info RPCs on a raw POSIX terminal shared by two nodes
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <xlink/posix.h>
#include <xlink/services.h>
#include <xlink/xlink.h>

enum { PACKET_MTU = 144 };

typedef struct {
    xlink_posix_t serial;
    uint8_t rx[PACKET_MTU + 4], tx[PACKET_MTU + 4];
    xlink_interface_t interface;
    xlink_route_t route;
    xlink_runtime_t* runtime;
    void* runtime_storage;
    xlink_executor_t executor;
    xlink_messenger_t* nodes[2];
    void* node_storage[2];
    xlink_services_t services[2];
    xlink_device_info_t info[2];
    uint16_t requested;
    bool server, complete;
    xlink_status_t result;
} station_t;

static volatile sig_atomic_t s_stopping;

static void stop(int signal_number) {
    (void)signal_number;
    s_stopping = 1;
}

static bool monotonic_ms(uint32_t* ms) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return false;
    }
    *ms = (uint32_t)now.tv_sec * 1000U + (uint32_t)(now.tv_nsec / 1000000L);
    return true;
}

static bool configure_tty(int fd, struct termios* original) {
    if (tcgetattr(fd, original) != 0) {
        return false;
    }
    struct termios raw = *original;
    raw.c_iflag = 0;
    raw.c_oflag = 0;
    raw.c_lflag = 0;
    raw.c_cflag = CS8 | CREAD | CLOCAL;
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    return cfsetispeed(&raw, B115200) == 0 && cfsetospeed(&raw, B115200) == 0 &&
           tcsetattr(fd, TCSAFLUSH, &raw) == 0;
}

static bool attach(station_t* s, size_t i, uint16_t id, uint32_t session) {
    s->info[i] = (xlink_device_info_t){.device_uid = {1},
                                       .instance_id = id,
                                       .capabilities =
                                           XLINK_CAP_RELIABLE | XLINK_CAP_RPC,
                                       .max_payload = XLINK_INFO_SIZE,
                                       .max_transactions = 1,
                                       .roles = XLINK_ROLE_LEAF,
                                       .protocol_major = 1};
    s->services[i].info = &s->info[i];
    const xlink_messaging_config_t mc = {
        .node = id,
        .session = session,
        .emit = xlink_messaging_emit_runtime,
        .emit_context = s->runtime,
        .pending_count = 1,
        .history_count = 4,
        .peer_count = 2,
        .max_payload = XLINK_INFO_SIZE,
        .max_reply = XLINK_INFO_SIZE,
        .retry_ms = 250,
        .timeout_ms = 1500,
        .history_ms = 2000,
        .max_attempts = 4,
        .default_service = xlink_services_dispatch,
        .default_service_context = &s->services[i]};
    size_t bytes, alignment;
    if (xlink_messaging_requirements(&mc, &bytes, &alignment) != XLINK_OK) {
        return false;
    }
    s->node_storage[i] = malloc(bytes);
    if (s->node_storage[i] == NULL ||
        xlink_messaging_init(&mc, s->node_storage[i], bytes, &s->nodes[i]) !=
            XLINK_OK) {
        return false;
    }
    const xlink_node_config_t node = {.id = id,
                                      .session = session,
                                      .receive = xlink_messaging_receive,
                                      .context = s->nodes[i]};
    return xlink_runtime_add_node(s->runtime, &node) == XLINK_OK;
}

static bool start(station_t* s, int fd, uint32_t session) {
    uint32_t neighbor = s->server ? 2U : 3U;
    if (xlink_posix_init(&s->serial, fd, XLINK_POSIX_SERIAL, neighbor,
                         PACKET_MTU, s->rx, sizeof(s->rx), s->tx,
                         sizeof(s->tx)) != XLINK_OK) {
        return false;
    }
    s->interface = (xlink_interface_t){.id = 0,
                                       .max_packet = PACKET_MTU,
                                       .transmit = xlink_posix_send,
                                       .context = &s->serial};
    s->route = (xlink_route_t){.first = s->server ? 1 : 10,
                               .last = s->server ? 1 : 11,
                               .interface_id = 0,
                               .next_hop = neighbor};
    size_t count = s->server ? 2U : 1U;
    const xlink_queue_class_t queue = {.count = 4, .packet_size = PACKET_MTU};
    const xlink_runtime_config_t rc = {.interfaces = &s->interface,
                                       .interface_count = 1,
                                       .routes = &s->route,
                                       .route_count = 1,
                                       .node_capacity = count,
                                       .queues = &queue,
                                       .queue_class_count = 1};
    size_t bytes, alignment;
    if (xlink_runtime_requirements(&rc, &bytes, &alignment) != XLINK_OK) {
        return false;
    }
    s->runtime_storage = malloc(bytes);
    return s->runtime_storage != NULL &&
           xlink_runtime_init(&rc, s->runtime_storage, bytes, &s->runtime) ==
               XLINK_OK &&
           attach(s, 0, s->server ? 10 : 1, session) &&
           (!s->server || attach(s, 1, 11, session)) &&
           xlink_executor_init(&s->executor, s->runtime, s->nodes, count) ==
               XLINK_OK;
}

static xlink_status_t ingest(void* context, uint32_t hop, const uint8_t* packet,
                             size_t size) {
    return xlink_runtime_ingress(context, 0, hop, packet, size);
}

static void completed(void* context, xlink_status_t status,
                      const xlink_msg_t* msg) {
    station_t* s = context;
    s->result = status;
    s->complete = true;
    if (status != XLINK_OK) {
        return;
    }
    if (msg == NULL || msg->source != s->requested ||
        msg->type != XLINK_RESPONSE || msg->port != XLINK_PORT_DEVICE_INFO ||
        msg->payload_len != XLINK_INFO_SIZE) {
        s->result = XLINK_CORRUPT;
        return;
    }
    unsigned instance = msg->payload[16] | ((unsigned)msg->payload[17] << 8);
    printf("%s node=%u session=%" PRIu32 " instance=%u\n",
           s->server ? "local" : "remote", (unsigned)msg->source, msg->session,
           instance);
    fflush(stdout);
}

static bool wait_tty(int fd, short events, int delay) {
    struct pollfd p = {.fd = fd, .events = events};
    if (poll(&p, 1, delay) < 0) {
        return errno == EINTR;
    }
    return (p.revents & (POLLERR | POLLHUP | POLLNVAL)) == 0;
}

static bool run(station_t* s, uint16_t destination) {
    uint32_t now;
    if (!monotonic_ms(&now)) {
        return false;
    }
    if (destination != 0U) {
        s->complete = false;
        s->requested = destination;
        xlink_send_options_t options = XLINK_SEND_OPTIONS_INIT;
        options.complete = completed;
        options.context = s;
        if (xlink_request_async(s->nodes[0], destination,
                                XLINK_PORT_DEVICE_INFO, NULL, 0, &options, now,
                                NULL) != XLINK_OK) {
            return false;
        }
    }
    while (!s_stopping) {
        size_t used;
        if (!monotonic_ms(&now)) {
            return false;
        }
        xlink_status_t rx =
            xlink_posix_read(&s->serial, 64, ingest, s->runtime);
        xlink_status_t dispatch =
            xlink_executor_step(&s->executor, now, 16, &used);
        xlink_status_t tx = xlink_posix_flush(&s->serial);
        if (rx == XLINK_IO || dispatch == XLINK_IO ||
            (tx != XLINK_OK && tx != XLINK_BUSY)) {
            return false;
        }
        if (destination != 0U && s->complete) {
            if (s->result == XLINK_TIMEOUT) {
                fprintf(stderr, "device-info node=%u timed out\n",
                        (unsigned)destination);
            } else if (s->result != XLINK_OK) {
                fprintf(stderr, "device-info node=%u status=%u\n",
                        (unsigned)destination, (unsigned)s->result);
            }
            return s->result == XLINK_OK;
        }
        uint32_t delay = 100U;
        uint32_t protocol_delay;
        if (xlink_executor_deadline(&s->executor, now, &protocol_delay) &&
            protocol_delay < delay) {
            delay = protocol_delay;
        }
        /* A suffix already held by the adapter will have no new fd wakeup. */
        if (s->serial.chunk_size != 0 || s->serial.stream.ready != 0) {
            delay = 1;
        }
        short events = POLLIN | (s->serial.tx_size != 0U ? POLLOUT : 0);
        if (!wait_tty(s->serial.fd, events, (int)delay)) {
            return false;
        }
    }
    return destination == 0U;
}

static bool drain(station_t* s) {
    uint32_t start_ms, now;
    if (!monotonic_ms(&start_ms)) {
        return false;
    }
    /* With ingress and retry timers stopped, only queued deliveries and
     * adapter writes can produce more work. */
    do {
        size_t used;
        if (!monotonic_ms(&now) || now - start_ms >= 2000U) {
            return false;
        }
        xlink_status_t work = xlink_runtime_poll(s->runtime, now, 8, &used);
        xlink_status_t tx = xlink_posix_flush(&s->serial);
        if ((work != XLINK_OK && work != XLINK_BUSY) ||
            (tx != XLINK_OK && tx != XLINK_BUSY)) {
            return false;
        }
        uint32_t delay;
        if (s->serial.tx_size == 0U &&
            !xlink_runtime_deadline(s->runtime, now, &delay)) {
            break;
        }
        if (!wait_tty(s->serial.fd, s->serial.tx_size != 0U ? POLLOUT : 0, 1)) {
            return false;
        }
    } while (true);
    /* A successful POSIX write finished borrowing tx. tcdrain is a separate
     * terminal-driver completion boundary before restoring its settings. */
    while (tcdrain(s->serial.fd) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    return true;
}

int main(int argc, char** argv) {
    if (argc != 4 || (strcmp(argv[1], "query") && strcmp(argv[1], "serve"))) {
        fprintf(stderr, "usage: %s query|serve TTY SESSION\n", argv[0]);
        return EXIT_FAILURE;
    }
    char* end;
    errno = 0;
    uintmax_t session = strtoumax(argv[3], &end, 10);
    if (argv[3][0] < '0' || argv[3][0] > '9' || *end || errno || !session ||
        session > UINT32_MAX) {
        fputs("SESSION must be a positive 32-bit decimal value\n", stderr);
        return EXIT_FAILURE;
    }
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0 ||
        sigaction(SIGTERM, &action, NULL) != 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }
    int fd = open(argv[2], O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        perror(argv[2]);
        return EXIT_FAILURE;
    }
    struct termios original;
    station_t station = {.server = strcmp(argv[1], "serve") == 0};
    bool configured = configure_tty(fd, &original);
    bool started = configured && start(&station, fd, (uint32_t)session);
    bool ok = started && run(&station, station.server ? 11 : 10) &&
              run(&station, station.server ? 0 : 11);
    if (started && !drain(&station)) {
        ok = false;
    }
    if (station.runtime != NULL) {
        xlink_runtime_destroy(station.runtime);
    }
    for (size_t i = 0; i < 2; ++i) {
        if (station.nodes[i] != NULL) {
            xlink_messaging_destroy(station.nodes[i]);
        }
        free(station.node_storage[i]);
    }
    free(station.runtime_storage);
    if (configured && tcsetattr(fd, TCSANOW, &original) != 0) {
        ok = false;
    }
    if (close(fd) != 0) {
        ok = false;
    }
    if (!ok) {
        fprintf(stderr, "serial deployment failed on %s\n", argv[2]);
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
