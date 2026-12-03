/**
 * \file            can_raw.h
 * \brief           Open the test's application-owned Linux CAN endpoint
 * \author          X-Gen Lab
 */
#ifndef XLINK_TEST_CAN_RAW_H
#define XLINK_TEST_CAN_RAW_H

#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

/* The deployment owns the socket's options, bind, poll and final close. */
static inline int test_open_can(const char* name) {
    unsigned index = if_nametoindex(name);
    if (!index)
        return -1;
    int fd = socket(AF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (fd < 0)
        return -1;
    const int enabled = 1;
    const struct sockaddr_can addr = {.can_family = AF_CAN,
                                      .can_ifindex = (int)index};
    if (setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &enabled,
                   sizeof(enabled)) ||
        bind(fd, (const struct sockaddr*)&addr, sizeof(addr))) {
        (void)close(fd);
        return -1;
    }
    return fd;
}

#endif /* XLINK_TEST_CAN_RAW_H */
