/**
 * \file            network_linux.h
 * \brief           Owned vcan sockets and raw PTY for the Linux RPC example
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_EXAMPLE_NETWORK_LINUX_H
#define XLINK_EXAMPLE_NETWORK_LINUX_H

#include <xlink/posix.h>

typedef struct {
    int fd;
    xlink_can_frame_t pending;
    unsigned received;
    bool held;
} network_can_socket_t;

typedef struct {
    network_can_socket_t can[2];
    xlink_posix_t serial[2];
    int tty[2];
} network_linux_t;

bool network_linux_open(network_linux_t* bench, const char* name);
void network_linux_close(network_linux_t* bench);
xlink_status_t network_linux_can_read(network_can_socket_t* socket,
                                      xlink_can_rx_t* rx, uint32_t now,
                                      xlink_link_receive_fn receive,
                                      void* context);
xlink_status_t network_linux_serial_step(xlink_posix_t* serial,
                                         xlink_link_receive_fn receive,
                                         void* context);
bool network_linux_clock(uint32_t* now);
bool network_linux_tick(uint32_t start, uint32_t* elapsed);

#endif /* XLINK_EXAMPLE_NETWORK_LINUX_H */
