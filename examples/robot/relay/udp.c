/**
 * \file            udp.c
 * \brief           One bounded record per connected IPv4 loopback datagram
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _POSIX_C_SOURCE 200809L
#include "links.h"

#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

uint64_t ref_now(void) {
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) {
        return UINT64_MAX;
    }
    return (uint64_t)value.tv_sec * UINT64_C(1000000) +
           (uint64_t)value.tv_nsec / 1000U;
}

bool ref_wait(int fd, short events, uint64_t deadline) {
    struct pollfd p = {.fd = fd, .events = events};
    for (;;) {
        uint64_t now = ref_now();
        if (now >= deadline || deadline - now > REF_IO_LIMIT_US) {
            return false;
        }
        int timeout_ms = (int)((deadline - now + 999U) / 1000U);
        int result = poll(&p, 1, timeout_ms);
        if (result >= 0 || errno != EINTR) {
            return result == 1 && p.revents == events && ref_now() < deadline;
        }
    }
}

bool ref_pair_close(ref_pair_t* pair) {
    bool ok = true;
    for (unsigned i = 0; i < 2; ++i) {
        if (pair->fd[i] >= 0) {
            ok = (close(pair->fd[i]) == 0) && ok;
            pair->fd[i] = -1;
        }
    }
    return ok;
}

bool ref_udp_open(ref_pair_t* pair) {
    struct sockaddr_in peers[2];
    ref_pair_t opened = {{-1, -1}};
    for (unsigned i = 0; i < 2; ++i) {
        peers[i] = (struct sockaddr_in){
            .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        socklen_t length = sizeof(peers[i]);
        opened.fd[i] =
            socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (opened.fd[i] < 0 ||
            bind(opened.fd[i], (const struct sockaddr*)&peers[i], length) !=
                0 ||
            getsockname(opened.fd[i], (struct sockaddr*)&peers[i], &length) !=
                0 ||
            length != sizeof(peers[i])) {
            (void)ref_pair_close(&opened);
            return false;
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        /* The kernel filters receive datagrams to this exact peer. */
        if (connect(opened.fd[i], (const struct sockaddr*)&peers[1U - i],
                    sizeof(peers[i])) != 0) {
            (void)ref_pair_close(&opened);
            return false;
        }
    }
    *pair = opened;
    return true;
}

static xlink_status_t socket_error(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ||
                   errno == ENOBUFS
               ? XLINK_BUSY
               : XLINK_IO;
}

xlink_status_t ref_udp_write(int fd, const uint8_t* bytes, uint16_t size) {
    if (!size || !bytes) {
        return XLINK_INVALID;
    }
    if (size > ROBOT_RECORD_CAPACITY) {
        return XLINK_NO_SPACE;
    }
    ssize_t sent = send(fd, bytes, size, MSG_DONTWAIT);
    return sent < 0 ? socket_error() : sent == size ? XLINK_OK : XLINK_IO;
}

xlink_status_t ref_udp_read(int fd, ref_record_t* output) {
    uint8_t bytes[ROBOT_RECORD_CAPACITY];
    /* Linux MSG_TRUNC returns the whole datagram length even when the data
     * area is too small. A truncated prefix is never admitted as a record. */
    ssize_t size = recv(fd, bytes, sizeof(bytes), MSG_TRUNC | MSG_DONTWAIT);
    if (size < 0) {
        return socket_error();
    }
    if (size > (ssize_t)sizeof(bytes) || size == 0) {
        return size ? XLINK_NO_SPACE : XLINK_CORRUPT;
    }
    memcpy(output->bytes, bytes, (size_t)size);
    output->size = (uint16_t)size;
    return XLINK_OK;
}

bool ref_udp_transfer(const ref_pair_t* pair, unsigned source,
                      const ref_record_t* input, uint64_t deadline,
                      ref_record_t* output) {
    xlink_status_t status;
    do {
        if (!ref_wait(pair->fd[source], POLLOUT, deadline)) {
            return false;
        }
        status = ref_udp_write(pair->fd[source], input->bytes, input->size);
    } while (status == XLINK_BUSY);
    if (status != XLINK_OK) {
        return false;
    }
    do {
        if (!ref_wait(pair->fd[1U - source], POLLIN, deadline)) {
            return false;
        }
        status = ref_udp_read(pair->fd[1U - source], output);
    } while (status == XLINK_BUSY);
    return status == XLINK_OK;
}
