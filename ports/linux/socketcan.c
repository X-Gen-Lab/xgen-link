/**
 * \file            socketcan.c
 * \brief           Linux descriptor handoff at CAN frame boundaries
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/socketcan.h>

#include <errno.h>
#include <linux/can.h>
#include <string.h>
#include <sys/socket.h>

static bool retryable(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ||
           errno == EINTR;
}

xlink_transport_offer_t
xlink_transport_socketcan_offer(void* descriptor,
                                const xlink_transport_frame_t* frame,
                                xlink_transport_ticket_t ticket) {
    (void)ticket;
    if (!descriptor || *(const int*)descriptor < 0 || !frame) {
        return XLINK_TRANSPORT_FAILED;
    }
    bool fd = (frame->flags & XLINK_TRANSPORT_FD) != 0U;
    if (!xlink_transport_frame_valid(frame, fd ? XLINK_TRANSPORT_FD_MTU
                                               : XLINK_TRANSPORT_CLASSIC_MTU)) {
        return XLINK_TRANSPORT_FAILED;
    }
    /* The Linux classic and FD layouts share the ID, length and data offsets.
     */
    struct canfd_frame native = {.can_id = frame->can_id | CAN_EFF_FLAG,
                                 .len = frame->size};
#ifdef CANFD_FDF
    native.flags = fd ? CANFD_FDF : 0U;
#endif
    if (frame->size) {
        memcpy(native.data, frame->data, frame->size);
    }
    size_t count = fd ? CANFD_MTU : CAN_MTU;
    ssize_t sent = send(*(const int*)descriptor, &native, count,
                        MSG_DONTWAIT | MSG_NOSIGNAL);
    if (sent < 0 && retryable()) {
        return XLINK_TRANSPORT_BUSY;
    }
    return sent == (ssize_t)count ? XLINK_TRANSPORT_COPIED
                                  : XLINK_TRANSPORT_FAILED;
}

xlink_status_t
xlink_transport_socketcan_read(int descriptor,
                               uint8_t data[XLINK_TRANSPORT_FD_MTU],
                               xlink_transport_frame_t* frame) {
    if (descriptor < 0 || !data || !frame) {
        return XLINK_INVALID;
    }
    struct canfd_frame native = {0};
    ssize_t got =
        recv(descriptor, &native, sizeof(native), MSG_DONTWAIT | MSG_TRUNC);
    if (got < 0) {
        return retryable() ? XLINK_BUSY : XLINK_IO;
    }
    if (got != CAN_MTU && got != CANFD_MTU) {
        return XLINK_CORRUPT;
    }
    if ((native.can_id & (CAN_EFF_FLAG | CAN_ERR_FLAG | CAN_RTR_FLAG)) !=
        CAN_EFF_FLAG) {
        return XLINK_NOT_FOUND;
    }
    bool fd = got == CANFD_MTU;
    xlink_transport_frame_t view = {
        .can_id = native.can_id & CAN_EFF_MASK,
        .flags = (uint8_t)(XLINK_TRANSPORT_EXTENDED |
                           (fd ? XLINK_TRANSPORT_FD : 0U)),
        .size = native.len,
        .data = data};
    if (!xlink_transport_frame_valid(&view, fd ? XLINK_TRANSPORT_FD_MTU
                                               : XLINK_TRANSPORT_CLASSIC_MTU)) {
        return XLINK_CORRUPT;
    }
    memcpy(data, native.data, view.size);
    *frame = view;
    return XLINK_OK;
}
