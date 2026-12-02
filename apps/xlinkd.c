/**
 * \file            xlinkd.c
 * \brief           Single-owner router between configured UDP and Unix peers
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include <xlink/runtime.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define ROUTE_LIMIT  256U
#define PACKET_LIMIT 2048U

typedef union {
    struct sockaddr address;
    struct sockaddr_in ipv4;
    struct sockaddr_un local;
} address_t;

typedef struct {
    address_t address;
    socklen_t size;
    uint8_t interface_id;
} neighbor_t;

typedef struct {
    xlink_route_t routes[ROUTE_LIMIT];
    neighbor_t neighbors[ROUTE_LIMIT];
    size_t route_count;
    size_t neighbor_count;
} deployment_t;

typedef struct {
    deployment_t* deployment;
    int fd;
    uint8_t id;
} port_t;

static volatile sig_atomic_t s_stop;

static void on_signal(int number) {
    (void)number;
    s_stop = 1;
}

static uint32_t now_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)now.tv_sec * 1000U + (uint32_t)(now.tv_nsec / 1000000L);
}

static bool number16(const char* text, unsigned long* number) {
    if (text == NULL || *text < '0' || *text > '9') {
        return false;
    }
    char* end;
    errno = 0;
    unsigned long n = strtoul(text, &end, 10);
    if (*end != '\0' || errno != 0 || n > UINT16_MAX) {
        return false;
    }
    *number = n;
    return true;
}

static bool same_neighbor(const neighbor_t* peer, const address_t* address) {
    if (peer->address.address.sa_family != address->address.sa_family) {
        return false;
    }
    if (address->address.sa_family == AF_INET) {
        return peer->address.ipv4.sin_port == address->ipv4.sin_port &&
               peer->address.ipv4.sin_addr.s_addr ==
                   address->ipv4.sin_addr.s_addr;
    }
    return address->local.sun_path[0] != '\0' &&
           strncmp(peer->address.local.sun_path, address->local.sun_path,
                   sizeof(address->local.sun_path)) == 0;
}

static bool parse_route(deployment_t* deployment, char* line) {
    char* comment = strchr(line, '#');
    if (comment != NULL) {
        *comment = '\0';
    }
    char* parts[5];
    size_t count = 0;
    char* rest = NULL;
    for (char* p = strtok_r(line, " \t\r\n", &rest); p != NULL;
         p = strtok_r(NULL, " \t\r\n", &rest)) {
        if (count == 5) {
            return false;
        }
        parts[count++] = p;
    }
    if (count == 0) {
        return true;
    }
    unsigned long destination;
    if (count < 3 || deployment->route_count == ROUTE_LIMIT ||
        !number16(parts[0], &destination) || destination == 0) {
        return false;
    }
    neighbor_t peer = {0};
    if (strcmp(parts[1], "unix") == 0 && count == 3) {
        if (parts[2][0] != '/' ||
            strlen(parts[2]) >= sizeof(peer.address.local.sun_path)) {
            return false;
        }
        peer.interface_id = 1;
        peer.address.local.sun_family = AF_UNIX;
        memcpy(peer.address.local.sun_path, parts[2], strlen(parts[2]) + 1);
        peer.size = sizeof(peer.address.local);
    } else if (strcmp(parts[1], "udp") == 0 && count == 4) {
        unsigned long port;
        if (!number16(parts[3], &port) || port == 0 ||
            inet_pton(AF_INET, parts[2], &peer.address.ipv4.sin_addr) != 1) {
            return false;
        }
        peer.address.ipv4.sin_family = AF_INET;
        peer.address.ipv4.sin_port = htons((uint16_t)port);
        peer.size = sizeof(peer.address.ipv4);
    } else {
        return false;
    }
    size_t i = 0;
    while (i < deployment->neighbor_count &&
           !same_neighbor(&deployment->neighbors[i], &peer.address)) {
        ++i;
    }
    if (i == deployment->neighbor_count) {
        deployment->neighbors[deployment->neighbor_count++] = peer;
    }
    deployment->routes[deployment->route_count++] =
        (xlink_route_t){.first = (uint16_t)destination,
                        .last = (uint16_t)destination,
                        .interface_id = peer.interface_id,
                        .next_hop = (uint32_t)i + 1};
    return true;
}

static bool load_routes(deployment_t* deployment, const char* path) {
    FILE* input = fopen(path, "r");
    if (input == NULL) {
        return false;
    }
    bool ok = true;
    char line[512];
    while (fgets(line, sizeof(line), input) != NULL) {
        if ((strchr(line, '\n') == NULL && !feof(input)) ||
            !parse_route(deployment, line)) {
            ok = false;
            break;
        }
    }
    ok = ok && !ferror(input) && deployment->route_count != 0;
    fclose(input);
    return ok;
}

static xlink_status_t transmit(void* context, uint32_t hop,
                               const uint8_t* packet, size_t size,
                               uint8_t priority) {
    port_t* port = context;
    (void)priority;
    if (hop == 0 || hop > port->deployment->neighbor_count) {
        return XLINK_INVALID;
    }
    neighbor_t* peer = &port->deployment->neighbors[hop - 1];
    if (port->id != peer->interface_id) {
        return XLINK_INVALID;
    }
    ssize_t n =
        sendto(port->fd, packet, size, 0, &peer->address.address, peer->size);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ||
                  errno == EINTR)) {
        return XLINK_BUSY;
    }
    return n >= 0 && (size_t)n == size ? XLINK_OK : XLINK_IO;
}

static void receive_one(xlink_runtime_t* runtime, const port_t* port) {
    uint8_t packet[PACKET_LIMIT];
    address_t sender = {0};
    struct iovec iov = {.iov_base = packet, .iov_len = sizeof(packet)};
    struct msghdr header = {.msg_name = &sender,
                            .msg_namelen = sizeof(sender),
                            .msg_iov = &iov,
                            .msg_iovlen = 1};
    ssize_t n = recvmsg(port->fd, &header, 0);
    if (n <= 0 || (header.msg_flags & MSG_TRUNC) != 0) {
        return;
    }
    for (size_t i = 0; i < port->deployment->neighbor_count; ++i) {
        if (same_neighbor(&port->deployment->neighbors[i], &sender)) {
            (void)xlink_runtime_ingress(runtime, port->id, (uint32_t)i + 1,
                                        packet, (size_t)n);
            return;
        }
    }
}

static int bind_port(const address_t* address, socklen_t size) {
    int fd = socket(address->address.sa_family, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        bind(fd, &address->address, size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int run(port_t ports[2], const sigset_t* wait_mask) {
    xlink_interface_t interfaces[2];
    for (unsigned i = 0; i < 2; ++i) {
        interfaces[i] = (xlink_interface_t){.id = (uint8_t)i,
                                            .max_packet = PACKET_LIMIT,
                                            .transmit = transmit,
                                            .context = &ports[i]};
    }
    const xlink_queue_class_t queues[] = {
        {.packet_size = 128, .count = 16},
        {.packet_size = PACKET_LIMIT, .count = 8}};
    deployment_t* d = ports[0].deployment;
    xlink_runtime_config_t config = {.interfaces = interfaces,
                                     .interface_count = 2,
                                     .routes = d->routes,
                                     .route_count = d->route_count,
                                     .queues = queues,
                                     .queue_class_count = 2,
                                     .reserved_urgent = 2,
                                     .reserved_feedback = 2,
                                     .queue_lifetime_ms = 3000,
                                     .forward = true,
                                     .group_history = 16,
                                     .group_lifetime_ms = 3000};
    size_t bytes, align;
    if (xlink_runtime_requirements(&config, &bytes, &align) != XLINK_OK) {
        fputs("Invalid routing or queue configuration\n", stderr);
        return 1;
    }
    xlink_runtime_t* runtime;
    void* memory = malloc(bytes);
    if (memory == NULL ||
        xlink_runtime_init(&config, memory, bytes, &runtime) != XLINK_OK) {
        free(memory);
        return 1;
    }
    struct sockaddr_in bound;
    socklen_t size = sizeof(bound);
    if (getsockname(ports[0].fd, (struct sockaddr*)&bound, &size) != 0) {
        xlink_runtime_destroy(runtime);
        free(memory);
        return 1;
    }
    printf("udp-port %u\n", (unsigned)ntohs(bound.sin_port));
    fflush(stdout);
    int result = 0;
    while (!s_stop) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(ports[0].fd, &readable);
        FD_SET(ports[1].fd, &readable);
        int max_fd = ports[0].fd > ports[1].fd ? ports[0].fd : ports[1].fd;
        uint32_t delay;
        struct timespec timeout;
        const struct timespec* limit = NULL;
        if (xlink_runtime_deadline(runtime, now_ms(), &delay)) {
            timeout.tv_sec = delay / 1000U;
            timeout.tv_nsec = (long)(delay % 1000U) * 1000000L;
            limit = &timeout;
        }
        /* Unmask shutdown atomically with sleeping. Local socket writability
         * cannot tell whether a remote datagram queue has room again. */
        if (pselect(max_fd + 1, &readable, NULL, NULL, limit, wait_mask) < 0) {
            if (errno == EINTR) {
                continue;
            }
            result = 1;
            break;
        }
        size_t used;
        (void)xlink_runtime_poll(runtime, now_ms(), 0, &used);
        for (unsigned i = 0; i < 2; ++i) {
            if (FD_ISSET(ports[i].fd, &readable)) {
                receive_one(runtime, &ports[i]);
            }
        }
        (void)xlink_runtime_poll(runtime, now_ms(), 32, &used);
    }
    xlink_runtime_destroy(runtime);
    free(memory);
    return result;
}

int main(int argc, char** argv) {
    unsigned long udp_port;
    address_t address = {0};
    address_t local = {0};
    if ((argc != 4 && argc != 5) || !number16(argv[1], &udp_port) ||
        argv[2][0] != '/' || strlen(argv[2]) >= sizeof(local.local.sun_path) ||
        inet_pton(AF_INET, argc == 5 ? argv[4] : "127.0.0.1",
                  &address.ipv4.sin_addr) != 1) {
        fputs("usage: xlinkd UDP_PORT ABSOLUTE_UNIX_SOCKET ROUTES_FILE "
              "[BIND_IPV4]\n",
              stderr);
        return 2;
    }
    deployment_t deployment = {0};
    if (!load_routes(&deployment, argv[3])) {
        fputs("Invalid or unreadable routes file\n", stderr);
        return 2;
    }
    address.ipv4.sin_family = AF_INET;
    address.ipv4.sin_port = htons((uint16_t)udp_port);
    local.local.sun_family = AF_UNIX;
    memcpy(local.local.sun_path, argv[2], strlen(argv[2]) + 1);
    port_t ports[2] = {{.deployment = &deployment, .id = 0},
                       {.deployment = &deployment, .id = 1}};
    struct sigaction stop = {.sa_handler = on_signal};
    sigemptyset(&stop.sa_mask);
    sigset_t stop_set, wait_mask;
    sigemptyset(&stop_set);
    sigaddset(&stop_set, SIGTERM);
    sigaddset(&stop_set, SIGINT);
    if (sigprocmask(SIG_BLOCK, &stop_set, &wait_mask) != 0 ||
        sigaction(SIGTERM, &stop, NULL) != 0 ||
        sigaction(SIGINT, &stop, NULL) != 0) {
        perror("install shutdown handlers");
        return 1;
    }
    sigdelset(&wait_mask, SIGTERM);
    sigdelset(&wait_mask, SIGINT);
    ports[0].fd = bind_port(&address, sizeof(address.ipv4));
    if (ports[0].fd < 0) {
        perror("bind UDP");
        return 1;
    }
    /* Restrict the local socket before it becomes visible to other users. */
    mode_t mask = umask(0077);
    ports[1].fd = bind_port(&local, sizeof(local.local));
    umask(mask);
    if (ports[1].fd < 0) {
        perror("bind Unix socket");
        close(ports[0].fd);
        return 1;
    }
    struct stat created, current;
    bool owned = lstat(argv[2], &created) == 0;
    int result = 1;
    if (ports[0].fd < FD_SETSIZE && ports[1].fd < FD_SETSIZE) {
        result = run(ports, &wait_mask);
    }
    close(ports[1].fd);
    close(ports[0].fd);
    if (owned && lstat(argv[2], &current) == 0 &&
        current.st_dev == created.st_dev && current.st_ino == created.st_ino) {
        unlink(argv[2]);
    }
    return result;
}
