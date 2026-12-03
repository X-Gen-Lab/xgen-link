/**
 * \file            test_posix.c
 * \brief           Real stream and datagram file descriptor contracts
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _XOPEN_SOURCE 700
#include <xlink/posix.h>

#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#define CHECK(v)                                                               \
    do {                                                                       \
        if (!(v)) {                                                            \
            fprintf(stderr, "failed at %d: %s\n", __LINE__, #v);               \
            return 1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    bool busy;
    size_t count;
    uint32_t neighbor;
    size_t size;
    uint8_t data[256];
} capture_t;

static xlink_status_t admit(void* context, uint32_t neighbor,
                            const uint8_t* packet, size_t size) {
    capture_t* result = context;
    if (result->busy) {
        return XLINK_BUSY;
    }
    if (size > sizeof(result->data)) {
        return XLINK_NO_SPACE;
    }
    result->neighbor = neighbor;
    result->size = size;
    memcpy(result->data, packet, size);
    result->count++;
    return XLINK_OK;
}

static int socket_exchange(xlink_posix_kind_t kind, int type) {
    int pair[2];
    CHECK(socketpair(AF_UNIX, type, 0, pair) == 0);
    uint8_t rx1[144], tx1[144], rx2[144], tx2[144];
    xlink_posix_t a, b;
    CHECK(xlink_posix_init(&a, pair[0], kind, 42, 128, rx1, sizeof(rx1), tx1,
                           sizeof(tx1)) == XLINK_OK);
    CHECK(xlink_posix_init(&b, pair[1], kind, 17, 128, rx2, sizeof(rx2), tx2,
                           sizeof(tx2)) == XLINK_OK);
    uint8_t data[128];
    memset(data, 3, sizeof(data));
    CHECK(xlink_posix_send(&a, 42, data, sizeof(data), 5) == XLINK_OK);
    CHECK(xlink_posix_send(&a, 42, data, sizeof(data), 5) == XLINK_BUSY);
    data[0] = 99;
    CHECK(xlink_posix_flush(&a) == XLINK_OK);
    capture_t result = {.busy = true};
    xlink_status_t status = XLINK_OK;
    for (size_t i = 0; i < 145 && status == XLINK_OK; ++i) {
        status =
            xlink_posix_read(&b, type == SOCK_DGRAM ? 128 : 1, admit, &result);
    }
    CHECK(status == XLINK_BUSY);
    result.busy = false;
    CHECK(xlink_posix_read(&b, 0, admit, &result) == XLINK_OK);
    CHECK(result.count == 1 && result.size == sizeof(data) &&
          result.data[0] == 3 && result.neighbor == 17);
    close(pair[0]);
    close(pair[1]);
    return 0;
}

static int udp_address(int* fd, struct sockaddr_in* address) {
    *fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (*fd < 0) {
        return 1;
    }
    *address = (struct sockaddr_in){.sin_family = AF_INET,
                                    .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(*address);
    if (bind(*fd, (const struct sockaddr*)address, len) != 0 ||
        getsockname(*fd, (struct sockaddr*)address, &len) != 0) {
        close(*fd);
        return 1;
    }
    return 0;
}

static int mapped_udp(void) {
    struct sockaddr_in address[3];
    int fds[3];
    for (size_t i = 0; i < 3; ++i) {
        CHECK(udp_address(&fds[i], &address[i]) == 0);
    }
    uint8_t rx[24], tx[24], rx1[24], tx1[24], payload[26] = {1, 2, 3};
    xlink_posix_t router, peer;
    CHECK(xlink_posix_init(&router, fds[0], XLINK_POSIX_DATAGRAM, 99, 24, rx,
                           24, tx, 24) == XLINK_OK);
    CHECK(xlink_posix_init(&peer, fds[1], XLINK_POSIX_DATAGRAM, 77, 24, rx1, 24,
                           tx1, 24) == XLINK_OK);
    const xlink_posix_peer_t to_router = {
        .next_hop = 123,
        .address = (const struct sockaddr*)&address[0],
        .length = sizeof(address[0])};
    const xlink_posix_peer_t to_peer = {.next_hop = 345,
                                        .address =
                                            (const struct sockaddr*)&address[1],
                                        .length = sizeof(address[1])};
    capture_t seen = {0};
    CHECK(xlink_posix_read(&router, 24, admit, &seen) == XLINK_NOT_FOUND);
    CHECK(xlink_posix_set_peers(&peer, &to_router, 1) == XLINK_OK);
    CHECK(xlink_posix_set_peers(&router, &to_peer, 1) == XLINK_OK);
    CHECK(xlink_posix_send(&peer, 0, payload, 8, 3) == XLINK_NOT_FOUND);
    CHECK(xlink_posix_send(&peer, 123, payload, 8, 3) == XLINK_OK);
    CHECK(xlink_posix_set_peers(&peer, NULL, 0) == XLINK_BUSY);
    CHECK(xlink_posix_flush(&peer) == XLINK_OK);
    CHECK(xlink_posix_read(&router, 24, admit, &seen) == XLINK_OK &&
          seen.count == 1 && seen.neighbor == 345 && seen.size == 8);
    CHECK(sendto(fds[2], payload, 10, 0, (const struct sockaddr*)&address[0],
                 sizeof(address[0])) == 10);
    CHECK(xlink_posix_read(&router, 24, admit, &seen) == XLINK_NOT_FOUND &&
          seen.count == 1);
    CHECK(sendto(fds[1], payload, 26, 0, (const struct sockaddr*)&address[0],
                 sizeof(address[0])) == 26);
    CHECK(xlink_posix_read(&router, 24, admit, &seen) == XLINK_NO_SPACE &&
          seen.count == 1);
    CHECK(xlink_posix_send(&router, 345, payload, 3, 4) == XLINK_OK);
    CHECK(xlink_posix_flush(&router) == XLINK_OK);
    CHECK(xlink_posix_read(&peer, 24, admit, &seen) == XLINK_OK &&
          seen.count == 2 && seen.neighbor == 123);
    for (size_t i = 0; i < 3; ++i) {
        close(fds[i]);
    }
    return 0;
}

static int stream_backpressure(void) {
    int pair[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    int size = 1024;
    CHECK(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) == 0);
    uint8_t rx[16000], tx[16002], input[16000], received[16002];
    memset(input, 0x68, sizeof(input));
    xlink_posix_t port;
    CHECK(xlink_posix_init(&port, pair[0], XLINK_POSIX_TCP, 7, sizeof(input),
                           rx, sizeof(rx), tx, sizeof(tx)) == XLINK_OK);
    CHECK(xlink_posix_send(&port, 7, input, sizeof(input), 0) == XLINK_OK);
    CHECK(xlink_posix_flush(&port) == XLINK_OK && port.tx_offset > 0U &&
          port.tx_size > port.tx_offset);
    size_t before = port.tx_offset;
    CHECK(xlink_posix_flush(&port) == XLINK_BUSY && port.tx_offset == before);
    size_t got = 0;
    while (port.tx_size != 0U) {
        ssize_t n = recv(pair[1], received + got, sizeof(received) - got, 0);
        CHECK(n > 0);
        got += (size_t)n;
        CHECK(xlink_posix_flush(&port) == XLINK_OK);
    }
    while (got < sizeof(received)) {
        ssize_t n = recv(pair[1], received + got, sizeof(received) - got, 0);
        CHECK(n > 0);
        got += (size_t)n;
    }
    CHECK(received[0] == 0x80 && received[1] == 0x3e &&
          !memcmp(received + 2, input, sizeof(input)));
    close(pair[1]);
    CHECK(xlink_posix_send(&port, 7, input, 12, 0) == XLINK_OK);
    CHECK(xlink_posix_flush(&port) == XLINK_IO);
    CHECK(xlink_posix_send(&port, 7, input, 12, 0) == XLINK_IO);
    close(pair[0]);
    return 0;
}

#if XLINK_HAS_SOCKETCAN
static int can_socket_framing(void) {
    int pair[2];
    CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
    xlink_can_frame_t frame = {.identifier = 0x123456U, .size = 48, .fd = true};
    xlink_can_frame_t got = {0};
    memset(frame.data, 0x2a, sizeof(frame.data));
    CHECK(xlink_socketcan_read(pair[1], &got) == XLINK_BUSY);
    CHECK(xlink_socketcan_write(&pair[0], &frame) == XLINK_OK);
    CHECK(xlink_socketcan_read(pair[1], &got) == XLINK_OK && got.fd &&
          got.size == 48 && got.identifier == frame.identifier &&
          !memcmp(frame.data, got.data, 48));
    frame.fd = false;
    frame.size = 8;
    CHECK(xlink_socketcan_write(&pair[0], &frame) == XLINK_OK);
    CHECK(xlink_socketcan_read(pair[1], &got) == XLINK_OK && !got.fd &&
          got.size == 8);
    frame.size = 9;
    CHECK(xlink_socketcan_write(&pair[0], &frame) == XLINK_INVALID);
    close(pair[0]);
    close(pair[1]);
    return 0;
}
#endif

/* A blocked first packet may share one read(2) with a complete second frame.
 * Retrying with no new input must neither consume the suffix nor reread it. */
static int serial_suffix(int master, xlink_posix_t* receiver) {
    const uint8_t first[] = {1, 0, 2}, second[] = {0xff, 0, 0, 3};
    uint8_t bytes[32];
    size_t n, m;
    CHECK(xlink_stream_encode(XLINK_STREAM_COBS, first, sizeof(first), bytes,
                              sizeof(bytes), &n) == XLINK_OK);
    CHECK(xlink_stream_encode(XLINK_STREAM_COBS, second, sizeof(second),
                              bytes + n, sizeof(bytes) - n, &m) == XLINK_OK);
    CHECK(write(master, bytes, n + m) == (ssize_t)(n + m));
    struct pollfd ready = {.fd = receiver->fd, .events = POLLIN};
    CHECK(poll(&ready, 1, 1000) == 1);
    capture_t seen = {.busy = true};
    CHECK(xlink_posix_read(receiver, sizeof(bytes), admit, &seen) ==
          XLINK_BUSY);
    CHECK(receiver->chunk_offset == n && receiver->chunk_size == n + m);
    CHECK(xlink_posix_read(receiver, 0, admit, &seen) == XLINK_BUSY);
    CHECK(seen.count == 0 && receiver->chunk_offset == n);
    seen.busy = false;
    CHECK(xlink_posix_read(receiver, 0, admit, &seen) == XLINK_OK);
    CHECK(seen.count == 1 && seen.size == sizeof(first) &&
          memcmp(seen.data, first, seen.size) == 0 &&
          receiver->chunk_offset == n);
    for (size_t i = 0; i < m; ++i) {
        CHECK(xlink_posix_read(receiver, 1, admit, &seen) == XLINK_OK);
    }
    CHECK(seen.count == 2 && seen.size == sizeof(second) &&
          memcmp(seen.data, second, seen.size) == 0 &&
          receiver->chunk_size == 0);
    return 0;
}

typedef struct {
    xlink_rs485_t bus;
    const uint8_t* borrowed;
    size_t size;
    uint64_t token;
    bool accepting, de, notified, line_idle;
} dma_model_t;

static void set_de(void* context, bool enabled) {
    dma_model_t* m = context;
    m->de = enabled;
}

static xlink_status_t start_dma(void* context, const uint8_t* bytes,
                                size_t size) {
    dma_model_t* m = context;
    ++m->token;
    m->borrowed = bytes;
    m->size = size;
    m->notified = false;
    m->line_idle = false;
    return XLINK_OK;
}

static bool idle(void* context) {
    const dma_model_t* m = context;
    return m->notified && m->line_idle;
}

static bool dma_notification(dma_model_t* m, uint64_t token) {
    if (!token || token != m->token || m->borrowed != NULL || m->notified) {
        return false;
    }
    m->notified = true;
    return true;
}

static xlink_status_t submit_dma(dma_model_t* m, const uint8_t* data,
                                 size_t size) {
    return m->accepting ? xlink_rs485_send(&m->bus, 3, data, size, 0)
                        : XLINK_BUSY;
}

static int serial_restart(int master, xlink_posix_t* receiver) {
    const xlink_rs485_ops_t ops = {set_de, start_dma, idle};
    uint8_t slot[24];
    uint64_t retired_token = 0;
    capture_t seen = {0};
    for (unsigned boot = 1; boot <= 2; ++boot) {
        dma_model_t m = {.token = (uint64_t)boot << 32, .accepting = true};
        CHECK(xlink_rs485_init(&m.bus, &ops, &m, slot, sizeof(slot), 0, 1) ==
              XLINK_OK);
        uint8_t payload[] = {(uint8_t)boot, 0, 0xff};
        CHECK(submit_dma(&m, payload, sizeof(payload)) == XLINK_OK);
        memset(payload, 0x5c, sizeof(payload));
        CHECK(xlink_rs485_poll(&m.bus, 0, true) == XLINK_OK && m.de);
        CHECK(xlink_rs485_poll(&m.bus, 1, true) == XLINK_OK &&
              m.borrowed == slot);
        uint64_t token = m.token;
        m.accepting = false;
        CHECK(submit_dma(&m, payload, sizeof(payload)) == XLINK_BUSY);
        CHECK(xlink_rs485_pending(&m.bus) && !dma_notification(&m, token));

        /* Model the final device read with a real PTY write. An event only
         * carries its immutable token, never an old buffer or owner pointer. */
        CHECK(write(master, m.borrowed, m.size) == (ssize_t)m.size);
        m.borrowed = NULL;
        CHECK(!dma_notification(&m, retired_token) && !m.notified);
        CHECK(dma_notification(&m, token));
        CHECK(!dma_notification(&m, token));
        CHECK(xlink_rs485_poll(&m.bus, 2, false) == XLINK_OK && m.de);
        CHECK(tcdrain(master) == 0);
        m.line_idle = true;
        CHECK(xlink_rs485_poll(&m.bus, 3, false) == XLINK_OK && !m.de);
        CHECK(xlink_rs485_pending(&m.bus));
        CHECK(xlink_rs485_poll(&m.bus, 4, false) == XLINK_OK &&
              !xlink_rs485_pending(&m.bus));
        CHECK(submit_dma(&m, payload, sizeof(payload)) == XLINK_BUSY);
        retired_token = token;
        memset(slot, 0xa5, sizeof(slot));
        struct pollfd ready = {.fd = receiver->fd, .events = POLLIN};
        CHECK(poll(&ready, 1, 1000) == 1);
        CHECK(xlink_posix_read(receiver, sizeof(slot), admit, &seen) ==
              XLINK_OK);
        CHECK(seen.count == boot && seen.size == sizeof(payload) &&
              seen.data[0] == boot && seen.data[1] == 0 &&
              seen.data[2] == 0xff);
    }
    return 0;
}

static int serial_pty(void) {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    char* path = ptsname(master);
    CHECK(path != NULL);
    int slave = open(path, O_RDWR | O_NOCTTY);
    CHECK(slave >= 0);
    struct termios tty;
    CHECK(tcgetattr(slave, &tty) == 0);
    tty.c_iflag = 0;
    tty.c_oflag = 0;
    tty.c_lflag = 0;
    tty.c_cflag = (tty.c_cflag & (tcflag_t) ~(CSIZE | PARENB | CSTOPB)) | CS8 |
                  CREAD | CLOCAL;
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;
    CHECK(tcsetattr(slave, TCSANOW, &tty) == 0);
    xlink_posix_t a, b;
    uint8_t tx_a[40], rx_a[40], tx_b[40], rx_b[40],
        data[] = {0, 1, 0, 0xff, 0, 10};
    CHECK(xlink_posix_init(&a, master, XLINK_POSIX_SERIAL, 17, 32, rx_a,
                           sizeof(rx_a), tx_a, sizeof(tx_a)) == XLINK_OK);
    CHECK(xlink_posix_init(&b, slave, XLINK_POSIX_SERIAL, 3, 32, rx_b,
                           sizeof(rx_b), tx_b, sizeof(tx_b)) == XLINK_OK);
    capture_t received = {0};
    CHECK(xlink_posix_send(&a, 17, data, sizeof(data), 3) == XLINK_OK);
    CHECK(xlink_posix_flush(&a) == XLINK_OK);
    for (unsigned i = 0; i < 16 && received.count == 0; ++i) {
        struct pollfd fd = {.fd = slave, .events = POLLIN};
        CHECK(poll(&fd, 1, 1000) > 0);
        CHECK(xlink_posix_read(&b, 4, admit, &received) == XLINK_OK);
    }
    CHECK(received.count == 1 && received.neighbor == 3 &&
          received.size == sizeof(data) &&
          !memcmp(received.data, data, sizeof(data)));
    CHECK(serial_suffix(master, &b) == 0);
    CHECK(serial_restart(master, &b) == 0);
    close(slave);
    close(master);
    return 0;
}

int main(void) {
    CHECK(serial_pty() == 0);
    CHECK(mapped_udp() == 0);
    CHECK(stream_backpressure() == 0);
#if XLINK_HAS_SOCKETCAN
    CHECK(can_socket_framing() == 0);
#endif
    CHECK(socket_exchange(XLINK_POSIX_TCP, SOCK_STREAM) == 0);
    CHECK(socket_exchange(XLINK_POSIX_DATAGRAM, SOCK_DGRAM) == 0);
    return 0;
}
