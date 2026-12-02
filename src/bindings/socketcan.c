/**
 * \file            socketcan.c
 * \brief           Linux CAN_RAW ingress and egress
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/posix.h>

#include <errno.h>
#include <limits.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <string.h>
#include <unistd.h>

static xlink_status_t socket_error(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ||
                   errno == ENOBUFS
               ? XLINK_BUSY
               : XLINK_IO;
}

static bool frame_length(bool fd, uint8_t size) {
    if (size <= 8U) {
        return true;
    }
    return fd && (size == 12U || size == 16U || size == 20U || size == 24U ||
                  size == 32U || size == 48U || size == 64U);
}

xlink_status_t xlink_socketcan_open(const char* name, bool fd_frames,
                                    int* descriptor) {
    if (name == NULL || descriptor == NULL) {
        return XLINK_INVALID;
    }
    unsigned index = if_nametoindex(name);
    if (index == 0U || index > INT_MAX) {
        return XLINK_NOT_FOUND;
    }
    int fd = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (fd < 0) {
        return XLINK_IO;
    }
    int enabled = 1;
    struct sockaddr_can address = {.can_family = AF_CAN,
                                   .can_ifindex = (int)index};
    if ((fd_frames && setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &enabled,
                                 sizeof(enabled)) != 0) ||
        bind(fd, (const struct sockaddr*)&address, sizeof(address)) != 0) {
        close(fd);
        return XLINK_IO;
    }
    *descriptor = fd;
    return XLINK_OK;
}

xlink_status_t xlink_socketcan_write(void* context,
                                     const xlink_can_frame_t* frame) {
    if (context == NULL || frame == NULL || frame->identifier > CAN_EFF_MASK ||
        !frame_length(frame->fd, frame->size)) {
        return XLINK_INVALID;
    }
    int fd = *(const int*)context;
    if (fd < 0) {
        return XLINK_INVALID;
    }
    /* linux/can.h specifies identical offsets for can_id, len and data across
     * both ABIs. The write size selects classic CAN or CAN FD in CAN_RAW. */
    struct canfd_frame native = {.can_id = frame->identifier | CAN_EFF_FLAG,
                                 .len = frame->size};
#ifdef CANFD_FDF
    native.flags = frame->fd ? CANFD_FDF : 0U;
#endif
    memcpy(native.data, frame->data, frame->size);
    size_t size = frame->fd ? CANFD_MTU : CAN_MTU;
    ssize_t written = send(fd, &native, size, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (written < 0) {
        return socket_error();
    }
    return (size_t)written == size ? XLINK_OK : XLINK_IO;
}

xlink_status_t xlink_socketcan_read(int fd, xlink_can_frame_t* frame) {
    if (fd < 0 || frame == NULL) {
        return XLINK_INVALID;
    }
    struct canfd_frame native = {0};
    ssize_t got = recv(fd, &native, sizeof(native), MSG_DONTWAIT | MSG_TRUNC);
    if (got < 0) {
        return socket_error();
    }
    if ((size_t)got != CAN_MTU && (size_t)got != CANFD_MTU) {
        return XLINK_CORRUPT;
    }
    if ((native.can_id & (CAN_EFF_FLAG | CAN_RTR_FLAG | CAN_ERR_FLAG)) !=
        CAN_EFF_FLAG) {
        return XLINK_NOT_FOUND;
    }
    bool is_fd = (size_t)got == CANFD_MTU;
    if (!frame_length(is_fd, native.len)) {
        return XLINK_CORRUPT;
    }
    frame->identifier = native.can_id & CAN_EFF_MASK;
    frame->fd = is_fd;
    frame->size = native.len;
    memcpy(frame->data, native.data, native.len);
    return XLINK_OK;
}
