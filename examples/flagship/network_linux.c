/**
 * \file            network_linux.c
 * \brief           Bounded SocketCAN and PTY I/O for one private Linux bench
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include "network_linux.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* Ask Linux for the link driver so a renamed physical CAN interface cannot
 * receive fixture traffic. The deployment creates the private vcan netdevice.
 */
static bool virtual_can(const char* name) {
    if (strlen(name) >= IFNAMSIZ) {
        return false;
    }
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    struct ethtool_drvinfo info = {.cmd = ETHTOOL_GDRVINFO};
    struct ifreq request = {.ifr_data = (char*)&info};
    memcpy(request.ifr_name, name, strlen(name) + 1U);
    bool ok = ioctl(fd, SIOCETHTOOL, &request) == 0 &&
              strcmp(info.driver, "vcan") == 0;
    close(fd);
    return ok;
}

static bool open_pty(int tty[2]) {
    int flags = O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK;
    tty[0] = posix_openpt(flags);
    char name[128];
    if (tty[0] < 0 || grantpt(tty[0]) != 0 || unlockpt(tty[0]) != 0 ||
        ptsname_r(tty[0], name, sizeof(name)) != 0) {
        return false;
    }
    tty[1] = open(name, flags);
    struct termios mode;
    if (tty[1] < 0 || tcgetattr(tty[1], &mode) != 0) {
        return false;
    }
    cfmakeraw(&mode);
    return tcsetattr(tty[1], TCSANOW, &mode) == 0;
}

bool network_linux_clock(uint32_t* now) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return false;
    }
    *now = (uint32_t)ts.tv_sec * 1000U + (uint32_t)ts.tv_nsec / 1000000U;
    return true;
}

bool network_linux_open(network_linux_t* bench, const char* name) {
    *bench =
        (network_linux_t){.can = {{.fd = -1}, {.fd = -1}}, .tty = {-1, -1}};
    if (!virtual_can(name)) {
        fprintf(stderr, "%s: expected a private vcan interface\n", name);
        return false;
    }
    if (xlink_socketcan_open(name, false, &bench->can[0].fd) != XLINK_OK ||
        xlink_socketcan_open(name, false, &bench->can[1].fd) != XLINK_OK ||
        !open_pty(bench->tty)) {
        fputs("could not open the two CAN sockets and raw PTY\n", stderr);
        network_linux_close(bench);
        return false;
    }
    return true;
}

void network_linux_close(network_linux_t* bench) {
    for (size_t i = 0; i < 2; ++i) {
        if (bench->can[i].fd >= 0) {
            close(bench->can[i].fd);
            bench->can[i].fd = -1;
        }
        if (bench->tty[i] >= 0) {
            close(bench->tty[i]);
            bench->tty[i] = -1;
        }
    }
}

xlink_status_t network_linux_can_read(network_can_socket_t* socket,
                                      xlink_can_rx_t* rx, uint32_t now,
                                      xlink_link_receive_fn receive,
                                      void* context) {
    for (size_t i = 0; i < 4; ++i) {
        if (!socket->held) {
            xlink_status_t status =
                xlink_socketcan_read(socket->fd, &socket->pending);
            if (status == XLINK_BUSY) {
                return XLINK_OK;
            }
            if (status != XLINK_OK) {
                return status;
            }
            socket->held = true;
        }
        xlink_status_t status =
            xlink_can_input(rx, now, &socket->pending, receive, context);
        /* BUSY rejects a new start frame. A completed packet retained in the
         * reassembly slot returns OK and is retried by xlink_can_maintain. */
        if (status == XLINK_BUSY) {
            return status;
        }
        socket->held = false;
        if (status == XLINK_OK) {
            ++socket->received;
        }
        if (status != XLINK_OK && status != XLINK_NOT_FOUND) {
            return status;
        }
    }
    return XLINK_OK;
}

xlink_status_t network_linux_serial_step(xlink_posix_t* serial,
                                         xlink_link_receive_fn receive,
                                         void* context) {
    xlink_status_t status = xlink_posix_flush(serial);
    if (status != XLINK_OK && status != XLINK_BUSY) {
        return status;
    }
    return xlink_posix_read(serial, sizeof(serial->chunk), receive, context);
}

bool network_linux_tick(uint32_t start, uint32_t* elapsed) {
    struct timespec pause = {.tv_nsec = 1000000L};
    if (nanosleep(&pause, NULL) != 0 && errno != EINTR) {
        return false;
    }
    uint32_t now;
    if (!network_linux_clock(&now)) {
        return false;
    }
    *elapsed = now - start;
    return true;
}
