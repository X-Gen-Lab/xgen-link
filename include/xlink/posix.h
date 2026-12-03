/**
 * \file            posix.h
 * \brief           Nonblocking borrowed POSIX and Linux SocketCAN descriptors
 * \author          X-Gen Lab
 */
#ifndef XLINK_POSIX_H
#define XLINK_POSIX_H

#include <xlink/config.h>

#if XLINK_HAS_POSIX
#include <sys/socket.h>
#include <xlink/bindings.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Serial/USB CDC, TCP/Unix stream or complete datagrams. */
typedef enum {
    XLINK_POSIX_SERIAL,
    XLINK_POSIX_TCP,
    XLINK_POSIX_DATAGRAM
} xlink_posix_kind_t;

/** \brief           Borrowed UDP peer address; endpoint outlives the port. */
typedef struct {
    uint32_t next_hop;
    const struct sockaddr* address;
    socklen_t length;
} xlink_posix_peer_t;

/** \brief           One serialized descriptor owner and its incremental I/O. */
typedef struct {
    int fd;
    xlink_posix_kind_t kind;
    uint32_t neighbor;
    size_t mtu;
    uint8_t* tx;
    size_t tx_capacity;
    size_t tx_size;
    size_t tx_offset;
    size_t tx_peer;
    uint8_t* rx;
    size_t rx_size;
    uint32_t rx_neighbor;
    const xlink_posix_peer_t* peers;
    size_t peer_count;
    xlink_stream_rx_t stream;
    uint8_t chunk[64];
    size_t chunk_size;
    size_t chunk_offset;
    bool connected;
    bool failed;
} xlink_posix_t;

/**
 * \brief           Bind one open fd and separate stable RX and TX storage
 * \details         Sets O_NONBLOCK and never closes the fd. Caller opens a
 *                  connected socket or configures a raw TTY. Datagram buffers
 *                  each cover mtu; stream TX covers stream_bound, RX covers
 *                  stream_init requirements. Stop polling before teardown.
 */
xlink_status_t xlink_posix_init(xlink_posix_t* port, int fd,
                                xlink_posix_kind_t kind, uint32_t neighbor,
                                size_t mtu, uint8_t* rx, size_t rx_capacity,
                                uint8_t* tx, size_t tx_capacity);

/**
 * \brief           Bind an immutable table to an unconnected IP UDP socket
 * \details         Each distinct next hop maps to one IPv4/IPv6 address and
 *                  UDP port. Unknown source addresses are rejected. Install
 *                  before traffic or while fully idle. Empty selects the
 *                  connected datagram mode with the configured neighbor.
 */
xlink_status_t xlink_posix_set_peers(xlink_posix_t* port,
                                     const xlink_posix_peer_t* peers,
                                     size_t count);

/** \brief           Copy one packet; success admits data to the egress slot. */
xlink_status_t xlink_posix_send(void* adapter, uint32_t next_hop,
                                const uint8_t* packet, size_t size,
                                uint8_t priority);

/**
 * \brief           Issue at most one nonblocking write; preserve partial stream
 *                  writes and retain queued bytes across BUSY.
 * \details         IO latches a failed descriptor. Stop using it and rebind
 *                  after the owner handles any uncertain remote delivery.
 */
xlink_status_t xlink_posix_flush(xlink_posix_t* port);

/**
 * \brief           Retry local delivery and issue at most one bounded read
 * \details         Stream work consumes up to budget input bytes. A datagram
 *                  is indivisible and read only when budget >= mtu. BUSY
 *                  retains a complete packet. Zero budget can retry delivery.
 *                  A framed stream stops at EOF or an invalid length.
 */
xlink_status_t xlink_posix_read(xlink_posix_t* port, size_t budget,
                                xlink_link_receive_fn receive, void* context);

#if XLINK_HAS_SOCKETCAN
/**
 * \brief           Open a nonblocking CAN_RAW socket on a configured netdevice
 * \details         Enable FD frames with fd_frames. The caller owns and closes
 *                  the resulting descriptor. Link bitrate belongs to the OS.
 */
xlink_status_t xlink_socketcan_open(const char* name, bool fd_frames,
                                    int* descriptor);

/** \brief           Submit one extended data frame; context points to an int
 * fd. */
xlink_status_t xlink_socketcan_write(void* context,
                                     const xlink_can_frame_t* frame);

/** \brief           Read one extended data frame; BUSY denotes an empty socket.
 */
xlink_status_t xlink_socketcan_read(int fd, xlink_can_frame_t* frame);
#endif

#ifdef __cplusplus
}
#endif
#endif /* XLINK_HAS_POSIX */
#endif /* XLINK_POSIX_H */
