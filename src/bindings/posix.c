/**
 * \file            posix.c
 * \brief           Bounded POSIX UART, TCP, UDP and Unix socket adapters
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/posix.h>

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

static bool transient_error(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static xlink_stream_kind_t framing(xlink_posix_kind_t kind) {
    return kind == XLINK_POSIX_SERIAL ? XLINK_STREAM_COBS : XLINK_STREAM_LENGTH;
}

xlink_status_t xlink_posix_init(xlink_posix_t* port, int fd,
                                xlink_posix_kind_t kind, uint32_t neighbor,
                                size_t mtu, uint8_t* rx, size_t rx_capacity,
                                uint8_t* tx, size_t tx_capacity) {
    if (port == NULL || fd < 0 || rx == NULL || tx == NULL || rx == tx ||
        mtu == 0U ||
        (kind != XLINK_POSIX_SERIAL && kind != XLINK_POSIX_TCP &&
         kind != XLINK_POSIX_DATAGRAM)) {
        return XLINK_INVALID;
    }
    size_t required = kind == XLINK_POSIX_DATAGRAM
                          ? mtu
                          : xlink_stream_bound(framing(kind), mtu);
    if (required == 0U || tx_capacity < required || rx_capacity < mtu) {
        return XLINK_NO_SPACE;
    }
    xlink_stream_rx_t decoder = {0};
    if (kind != XLINK_POSIX_DATAGRAM) {
        xlink_status_t status =
            xlink_stream_init(&decoder, framing(kind), rx, rx_capacity, mtu);
        if (status != XLINK_OK) {
            return status;
        }
    }
    bool connected = false;
    if (kind != XLINK_POSIX_SERIAL) {
        int type = 0;
        socklen_t type_size = sizeof(type);
        if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) != 0 ||
            (kind == XLINK_POSIX_TCP && type != SOCK_STREAM) ||
            (kind == XLINK_POSIX_DATAGRAM && type != SOCK_DGRAM &&
             type != SOCK_SEQPACKET)) {
            return XLINK_INVALID;
        }
        struct sockaddr_storage remote;
        socklen_t remote_size = sizeof(remote);
        connected =
            getpeername(fd, (struct sockaddr*)&remote, &remote_size) == 0;
        if (!connected && kind == XLINK_POSIX_TCP) {
            return XLINK_INVALID;
        }
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        return XLINK_IO;
    }
#if defined(SO_NOSIGPIPE) && !defined(MSG_NOSIGNAL)
    if (kind == XLINK_POSIX_TCP) {
        int enabled = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled,
                       sizeof(enabled)) != 0) {
            return XLINK_IO;
        }
    }
#endif
    *port = (xlink_posix_t){.fd = fd,
                            .kind = kind,
                            .neighbor = neighbor,
                            .mtu = mtu,
                            .rx = rx,
                            .tx = tx,
                            .tx_capacity = tx_capacity,
                            .stream = decoder,
                            .connected = connected};
    return XLINK_OK;
}

static bool valid_address(const struct sockaddr* addr, socklen_t length) {
    if (addr == NULL || length < sizeof(addr->sa_family)) {
        return false;
    }
    return (addr->sa_family == AF_INET &&
            length == sizeof(struct sockaddr_in)) ||
           (addr->sa_family == AF_INET6 &&
            length == sizeof(struct sockaddr_in6));
}

static bool same_address(const struct sockaddr* left,
                         const struct sockaddr* right) {
    if (left->sa_family != right->sa_family) {
        return false;
    }
    if (left->sa_family == AF_INET) {
        const struct sockaddr_in* a = (const struct sockaddr_in*)left;
        const struct sockaddr_in* b = (const struct sockaddr_in*)right;
        return a->sin_port == b->sin_port &&
               a->sin_addr.s_addr == b->sin_addr.s_addr;
    }
    const struct sockaddr_in6* a = (const struct sockaddr_in6*)left;
    const struct sockaddr_in6* b = (const struct sockaddr_in6*)right;
    return a->sin6_port == b->sin6_port &&
           a->sin6_scope_id == b->sin6_scope_id &&
           memcmp(&a->sin6_addr, &b->sin6_addr, sizeof(a->sin6_addr)) == 0;
}

xlink_status_t xlink_posix_set_peers(xlink_posix_t* port,
                                     const xlink_posix_peer_t* peers,
                                     size_t count) {
    if (port == NULL || port->kind != XLINK_POSIX_DATAGRAM ||
        (count != 0U && (peers == NULL || port->connected))) {
        return XLINK_INVALID;
    }
    if (port->tx_size != 0U || port->rx_size != 0U) {
        return XLINK_BUSY;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!valid_address(peers[i].address, peers[i].length)) {
            return XLINK_INVALID;
        }
        for (size_t j = 0; j < i; ++j) {
            if (peers[j].next_hop == peers[i].next_hop ||
                same_address(peers[j].address, peers[i].address)) {
                return XLINK_INVALID;
            }
        }
    }
    port->peers = peers;
    port->peer_count = count;
    return XLINK_OK;
}

xlink_status_t xlink_posix_send(void* adapter, uint32_t next_hop,
                                const uint8_t* packet, size_t size,
                                uint8_t priority) {
    xlink_posix_t* port = adapter;
    if (port == NULL || packet == NULL || size == 0U || priority > 7U) {
        return XLINK_INVALID;
    }
    if (port->failed) {
        return XLINK_IO;
    }
    if (size > port->mtu) {
        return XLINK_NO_SPACE;
    }
    if (port->tx_size != 0U) {
        return XLINK_BUSY;
    }
    if (port->peer_count == 0U) {
        if ((port->kind == XLINK_POSIX_DATAGRAM && !port->connected) ||
            next_hop != port->neighbor) {
            return XLINK_NOT_FOUND;
        }
    } else {
        size_t i = 0U;
        while (i < port->peer_count && port->peers[i].next_hop != next_hop) {
            ++i;
        }
        if (i == port->peer_count) {
            return XLINK_NOT_FOUND;
        }
        port->tx_peer = i;
    }
    port->tx_offset = 0U;
    if (port->kind == XLINK_POSIX_DATAGRAM) {
        memcpy(port->tx, packet, size);
        port->tx_size = size;
        return XLINK_OK;
    }
    return xlink_stream_encode(framing(port->kind), packet, size, port->tx,
                               port->tx_capacity, &port->tx_size);
}

xlink_status_t xlink_posix_flush(xlink_posix_t* port) {
    if (port == NULL) {
        return XLINK_INVALID;
    }
    if (port->failed) {
        return XLINK_IO;
    }
    if (port->tx_size == 0U) {
        return XLINK_OK;
    }
    size_t count = port->tx_size - port->tx_offset;
    const uint8_t* data = port->tx + port->tx_offset;
    ssize_t length;
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    if (port->kind == XLINK_POSIX_SERIAL) {
        length = write(port->fd, data, count);
    } else if (port->peer_count != 0U) {
        const xlink_posix_peer_t* peer = &port->peers[port->tx_peer];
        length =
            sendto(port->fd, data, count, flags, peer->address, peer->length);
    } else {
        length = send(port->fd, data, count, flags);
    }
    if (length < 0 && transient_error()) {
        return XLINK_BUSY;
    }
    if (length <= 0 ||
        (port->kind == XLINK_POSIX_DATAGRAM && (size_t)length != count)) {
        port->failed = true;
        return XLINK_IO;
    }
    port->tx_offset += (size_t)length;
    if (port->tx_offset == port->tx_size) {
        port->tx_size = 0U;
        port->tx_offset = 0U;
    }
    return XLINK_OK;
}

static xlink_status_t receive_datagram(xlink_posix_t* port, size_t budget,
                                       xlink_link_receive_fn receive,
                                       void* context) {
    if (!port->connected && port->peer_count == 0U) {
        return XLINK_NOT_FOUND;
    }
    if (port->rx_size == 0U) {
        if (budget < port->mtu) {
            return XLINK_OK;
        }
        struct sockaddr_storage source;
        struct iovec iov = {.iov_base = port->rx, .iov_len = port->mtu};
        struct msghdr msg = {.msg_iov = &iov,
                             .msg_iovlen = 1U,
                             .msg_name = &source,
                             .msg_namelen = sizeof(source)};
        ssize_t length = recvmsg(port->fd, &msg, 0);
        if (length < 0) {
            return transient_error() ? XLINK_OK : XLINK_IO;
        }
        if ((msg.msg_flags & MSG_TRUNC) != 0) {
            return XLINK_NO_SPACE;
        }
        if (length == 0) {
            return XLINK_CORRUPT;
        }
        uint32_t neighbor = port->neighbor;
        if (port->peer_count != 0U) {
            const struct sockaddr* addr = (const struct sockaddr*)&source;
            if (!valid_address(addr, msg.msg_namelen)) {
                return XLINK_NOT_FOUND;
            }
            size_t i = 0U;
            while (i < port->peer_count &&
                   !same_address(addr, port->peers[i].address)) {
                ++i;
            }
            if (i == port->peer_count) {
                return XLINK_NOT_FOUND;
            }
            neighbor = port->peers[i].next_hop;
        }
        port->rx_size = (size_t)length;
        port->rx_neighbor = neighbor;
    }
    xlink_status_t status =
        receive(context, port->rx_neighbor, port->rx, port->rx_size);
    if (status != XLINK_BUSY) {
        port->rx_size = 0U;
    }
    return status;
}

static xlink_status_t receive_stream(xlink_posix_t* port, size_t budget,
                                     xlink_link_receive_fn receive,
                                     void* context) {
    if (port->chunk_size == 0U && port->stream.ready == 0U && budget != 0U) {
        size_t count =
            budget < sizeof(port->chunk) ? budget : sizeof(port->chunk);
        ssize_t length = read(port->fd, port->chunk, count);
        if (length < 0 && transient_error()) {
            return XLINK_OK;
        }
        if (length == 0 && port->kind == XLINK_POSIX_SERIAL) {
            /* Raw TTY configurations with VMIN=0 may report an empty read. */
            return XLINK_OK;
        }
        if (length <= 0) {
            port->failed = true;
            return XLINK_IO;
        }
        port->chunk_size = (size_t)length;
    }
    size_t size = port->chunk_size - port->chunk_offset;
    if (size > budget) {
        size = budget;
    }
    size_t used = 0U;
    xlink_status_t status = xlink_stream_feed(&port->stream, port->neighbor,
                                              port->chunk + port->chunk_offset,
                                              size, &used, receive, context);
    port->chunk_offset += used;
    if (port->chunk_offset == port->chunk_size) {
        port->chunk_offset = 0U;
        port->chunk_size = 0U;
    }
    if (port->kind == XLINK_POSIX_TCP && port->stream.discard) {
        port->failed = true;
    }
    return status;
}

xlink_status_t xlink_posix_read(xlink_posix_t* port, size_t budget,
                                xlink_link_receive_fn receive, void* context) {
    if (port == NULL || receive == NULL) {
        return XLINK_INVALID;
    }
    if (port->failed) {
        return XLINK_IO;
    }
    return port->kind == XLINK_POSIX_DATAGRAM
               ? receive_datagram(port, budget, receive, context)
               : receive_stream(port, budget, receive, context);
}
