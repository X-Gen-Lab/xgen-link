/**
 * \file            record_io.c
 * \brief           Run both record bindings over Linux IPv4 and a real PTY
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xlink/bindings/uart/uart.h>
#include <xlink/bindings/udp/udp.h>
#include <xlink/ports/linux/record_io.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);    \
            abort();                                                           \
        }                                                                      \
    } while (0)

enum { CAPACITY = 128 };

typedef struct {
    const uint8_t* data;
    size_t size;
    unsigned offered;
    bool blocked;
} observation_t;

static xlink_status_t observe(void* context, const xlink_record_t* record) {
    observation_t* observation = context;
    CHECK(record->size == observation->size &&
          memcmp(record->data, observation->data, observation->size) == 0);
    ++observation->offered;
    return observation->blocked ? XLINK_BUSY : XLINK_OK;
}

static void readable(int fd) {
    struct pollfd events = {.fd = fd, .events = POLLIN};
    CHECK(poll(&events, 1, 2000) == 1 && (events.revents & POLLIN));
}

static void connected_udp(const uint8_t* wire, uint16_t size) {
    struct sockaddr_in addresses[2] = {
        {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)},
        {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)}};
    int fd[2];
    for (unsigned i = 0; i < 2; ++i) {
        fd[i] = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
        CHECK(fd[i] >= 0 && xlink_linux_udp_prepare(fd[i]) != XLINK_OK);
        socklen_t address_size = sizeof(addresses[i]);
        CHECK(bind(fd[i], (const struct sockaddr*)&addresses[i],
                   address_size) == 0);
        CHECK(getsockname(fd[i], (struct sockaddr*)&addresses[i],
                          &address_size) == 0 &&
              address_size == sizeof(addresses[i]));
    }
    int foreign = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    CHECK(foreign >= 0 &&
          sendto(foreign, wire, size, 0, (const struct sockaddr*)&addresses[1],
                 sizeof(addresses[1])) == size);
    readable(fd[1]);
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(connect(fd[i], (const struct sockaddr*)&addresses[1U - i],
                      sizeof(addresses[i])) == 0);
        CHECK(xlink_linux_udp_prepare(fd[i]) == XLINK_OK);
        int pmtu = 0;
        socklen_t length = sizeof(pmtu);
        CHECK(getsockopt(fd[i], IPPROTO_IP, IP_MTU_DISCOVER, &pmtu, &length) ==
                  0 &&
              pmtu == IP_PMTUDISC_DO);
    }
    uint8_t storage[CAPACITY];
    observation_t observed = {wire, size, 0, true};
    const xlink_udp_config_t receiver = {.storage = storage,
                                         .capacity = sizeof(storage),
                                         .max_datagram = sizeof(storage),
                                         .residence_us = 100,
                                         .read = xlink_linux_udp_read,
                                         .io_context = &fd[1],
                                         .accept = observe,
                                         .accept_context = &observed};
    const xlink_udp_config_t sender = {.max_datagram = sizeof(storage),
                                       .write = xlink_linux_udp_write,
                                       .io_context = &fd[0]};
    xlink_udp_t tx = {0}, rx = {0};
    CHECK(xlink_udp_init(&tx, &sender) == XLINK_OK &&
          xlink_udp_init(&rx, &receiver) == XLINK_OK);
    CHECK(xlink_udp_rx_step(&rx, 2) == XLINK_DENIED && observed.offered == 0);
    CHECK(xlink_udp_rx_step(&rx, 2) == XLINK_BUSY);
    CHECK(sendto(foreign, wire, size, 0, (const struct sockaddr*)&addresses[1],
                 sizeof(addresses[1])) == size &&
          close(foreign) == 0);
    CHECK(xlink_udp_rx_step(&rx, 2) == XLINK_BUSY && observed.offered == 0);

    const uint8_t oversized[CAPACITY + 1] = {0};
    CHECK(send(fd[0], oversized, sizeof(oversized), MSG_NOSIGNAL) ==
          sizeof(oversized));
    readable(fd[1]);
    CHECK(xlink_udp_rx_step(&rx, 3) == XLINK_NO_SPACE && observed.offered == 0);
    CHECK(send(fd[0], oversized, 0, MSG_NOSIGNAL) == 0);
    readable(fd[1]);
    CHECK(xlink_udp_rx_step(&rx, 4) == XLINK_CORRUPT && observed.offered == 0);
    xlink_record_t record = {wire, size, 4, 14};
    CHECK(xlink_udp_submit(&tx, &record, 5) == XLINK_OK &&
          xlink_udp_submit(&tx, &record, 5) == XLINK_OK);
    readable(fd[1]);
    CHECK(xlink_udp_rx_step(&rx, 6) == XLINK_BUSY && observed.offered == 1);
    observed.blocked = false;
    CHECK(xlink_udp_rx_step(&rx, 7) == XLINK_OK && observed.offered == 2);
    CHECK(xlink_udp_rx_step(&rx, 8) == XLINK_OK && observed.offered == 3);
    CHECK(xlink_udp_rx_step(&rx, 9) == XLINK_BUSY && observed.offered == 3);
    CHECK(xlink_udp_deinit(&tx) == XLINK_OK &&
          xlink_udp_deinit(&rx) == XLINK_OK);
    CHECK(close(fd[0]) == 0 && close(fd[1]) == 0);
}

static void serial_pty(const uint8_t* wire, uint16_t size) {
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    char name[128];
    CHECK(ptsname_r(master, name, sizeof(name)) == 0);
    int slave = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    CHECK(slave >= 0 &&
          xlink_linux_serial_prepare(slave, 12345) == XLINK_UNSUPPORTED &&
          xlink_linux_serial_prepare(slave, 115200) == XLINK_OK);
    CHECK(xlink_linux_udp_prepare(slave) != XLINK_OK);

    size_t count = 77;
    uint8_t input[5];
    CHECK(xlink_linux_serial_read(&slave, input, sizeof(input), &count) ==
              XLINK_BUSY &&
          count == 77);
    uint8_t temp[2 * (CAPACITY + 4) + 1], staging[CAPACITY + 4];
    observation_t observed = {wire, size, 0, false};
    const xlink_uart_tx_config_t sender = {temp, sizeof(temp), CAPACITY,
                                           xlink_linux_serial_write, &master};
    const xlink_uart_rx_config_t receiver = {
        staging, sizeof(staging), CAPACITY, 1000, observe, &observed};
    xlink_uart_tx_t tx = {0};
    xlink_uart_rx_t rx = {0};
    CHECK(xlink_uart_tx_init(&tx, &sender) == XLINK_OK &&
          xlink_uart_rx_init(&rx, &receiver) == XLINK_OK);
    xlink_record_t record = {wire, size, 1, 100};
    CHECK(xlink_uart_tx_submit(&tx, &record, 1) == XLINK_OK);
    for (uint64_t now = 1; now <= 5 && xlink_uart_tx_pending(&tx); ++now) {
        CHECK(xlink_uart_tx_step(&tx, now) == XLINK_OK);
    }
    CHECK(!xlink_uart_tx_pending(&tx));
    /* The small read buffer forces on-wire frames to arrive in chunks. */
    for (uint64_t now = 10; now < 100 && !observed.offered; ++now) {
        readable(slave);
        CHECK(xlink_linux_serial_read(&slave, input, sizeof(input), &count) ==
                  XLINK_OK &&
              count > 0 && count <= sizeof(input));
        size_t consumed;
        CHECK(xlink_uart_rx_feed(&rx, input, count, now, now, &consumed) ==
                  XLINK_OK &&
              consumed == count);
    }
    CHECK(observed.offered == 1);
    CHECK(xlink_uart_tx_deinit(&tx) == XLINK_OK &&
          xlink_uart_rx_deinit(&rx) == XLINK_OK);
    CHECK(close(master) == 0 && close(slave) == 0);
}

int main(void) {
    static const uint8_t payload[] = {0xc0, 0xdb, 0, 0x11, 0x13, 0xff, 0x01};
    connected_udp(payload, sizeof(payload));
    serial_pty(payload, sizeof(payload));
    return 0;
}
