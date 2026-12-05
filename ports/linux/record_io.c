/**
 * \file            record_io.c
 * \brief           Nonblocking serial and connected UDP descriptor access
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/udp.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>
#include <xlink/ports/linux/record_io.h>

typedef union {
    struct sockaddr address;
    struct sockaddr_in ipv4;
    struct sockaddr_in6 ipv6;
    struct sockaddr_storage storage;
} peer_t;

static int live_descriptor(const void* context) {
    return context ? *(const int*)context : -1;
}

static xlink_status_t report_error(void) {
    if (errno == EMSGSIZE) {
        return XLINK_NO_SPACE;
    }
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ||
                   errno == ENOBUFS
               ? XLINK_BUSY
               : XLINK_IO;
}

static bool read_peer(int fd, peer_t* peer) {
    socklen_t length = sizeof(*peer);
    return getpeername(fd, &peer->address, &length) == 0 &&
           ((peer->address.sa_family == AF_INET &&
             length == sizeof(peer->ipv4)) ||
            (peer->address.sa_family == AF_INET6 &&
             length == sizeof(peer->ipv6)));
}

static bool socket_has(int fd, int option, int expected) {
    int value;
    socklen_t size = sizeof(value);
    return getsockopt(fd, SOL_SOCKET, option, &value, &size) == 0 &&
           size == sizeof(value) && value == expected;
}

static bool no_datagram_aggregation(int fd) {
    int disabled = 0;
#ifdef UDP_SEGMENT
    if (setsockopt(fd, IPPROTO_UDP, UDP_SEGMENT, &disabled, sizeof(disabled)) !=
            0 &&
        errno != ENOPROTOOPT && errno != EOPNOTSUPP) {
        return false;
    }
#endif
#ifdef UDP_GRO
    if (setsockopt(fd, IPPROTO_UDP, UDP_GRO, &disabled, sizeof(disabled)) !=
            0 &&
        errno != ENOPROTOOPT && errno != EOPNOTSUPP) {
        return false;
    }
#endif
    (void)fd;
    (void)disabled;
    return true;
}

xlink_status_t xlink_linux_udp_prepare(int descriptor) {
    if (descriptor < 0) {
        return XLINK_INVALID;
    }
    peer_t peer = {0};
    if (!read_peer(descriptor, &peer) ||
        !socket_has(descriptor, SO_TYPE, SOCK_DGRAM) ||
        !socket_has(descriptor, SO_PROTOCOL, IPPROTO_UDP)) {
        return XLINK_INVALID;
    }

    /* Keep one kernel submission equivalent to one UDP datagram. The PMTU
     * policy refuses fragmentation when path information is insufficient. */
    bool ipv4 = peer.address.sa_family == AF_INET ||
                IN6_IS_ADDR_V4MAPPED(&peer.ipv6.sin6_addr);
    int pmtu = ipv4 ? IP_PMTUDISC_DO : IPV6_PMTUDISC_DO;
    int level = ipv4 ? IPPROTO_IP : IPPROTO_IPV6;
    int option = ipv4 ? IP_MTU_DISCOVER : IPV6_MTU_DISCOVER;
    return setsockopt(descriptor, level, option, &pmtu, sizeof(pmtu)) == 0 &&
                   no_datagram_aggregation(descriptor)
               ? XLINK_OK
               : XLINK_IO;
}

xlink_status_t xlink_linux_udp_write(void* context, const uint8_t* data,
                                     uint16_t size) {
    int fd = live_descriptor(context);
    if (fd < 0 || !data || !size) {
        return XLINK_INVALID;
    }
    ssize_t sent = send(fd, data, size, MSG_DONTWAIT | MSG_NOSIGNAL);
    return sent < 0 ? report_error() : sent == size ? XLINK_OK : XLINK_IO;
}

static bool same_peer(const peer_t* expected, const peer_t* actual,
                      socklen_t length) {
    if (expected->address.sa_family != actual->address.sa_family) {
        return false;
    }
    if (expected->address.sa_family == AF_INET) {
        return length == sizeof(actual->ipv4) &&
               actual->ipv4.sin_port == expected->ipv4.sin_port &&
               actual->ipv4.sin_addr.s_addr == expected->ipv4.sin_addr.s_addr;
    }
    return length == sizeof(actual->ipv6) &&
           actual->ipv6.sin6_port == expected->ipv6.sin6_port &&
           actual->ipv6.sin6_scope_id == expected->ipv6.sin6_scope_id &&
           memcmp(&actual->ipv6.sin6_addr, &expected->ipv6.sin6_addr,
                  sizeof(actual->ipv6.sin6_addr)) == 0;
}

xlink_status_t xlink_linux_udp_read(void* context, uint8_t* output,
                                    uint16_t capacity, uint16_t* size) {
    int fd = live_descriptor(context);
    if (fd < 0 || !output || !capacity || !size) {
        return XLINK_INVALID;
    }
    peer_t from = {0};
    socklen_t length = sizeof(from);
    ssize_t received = recvfrom(fd, output, capacity, MSG_DONTWAIT | MSG_TRUNC,
                                &from.address, &length);
    if (received < 0) {
        return report_error();
    }
    /* A datagram queued before connect can still exist. Compare the source
     * returned with this datagram as well as using kernel peer filtering. */
    peer_t expected = {0};
    if (!read_peer(fd, &expected) || !same_peer(&expected, &from, length)) {
        return XLINK_DENIED;
    }
    if (!received || received > capacity) {
        return received ? XLINK_NO_SPACE : XLINK_CORRUPT;
    }
    *size = (uint16_t)received;
    return XLINK_OK;
}

static speed_t serial_speed(uint32_t bitrate) {
    switch (bitrate) {
        case 9600:
            return B9600;
        case 19200:
            return B19200;
        case 38400:
            return B38400;
        case 57600:
            return B57600;
        case 115200:
            return B115200;
        case 230400:
            return B230400;
        case 460800:
            return B460800;
        case 921600:
            return B921600;
        default:
            return B0;
    }
}

xlink_status_t xlink_linux_serial_prepare(int descriptor, uint32_t bitrate) {
    if (descriptor < 0) {
        return XLINK_INVALID;
    }
    speed_t speed = serial_speed(bitrate);
    if (speed == B0) {
        return XLINK_UNSUPPORTED;
    }
    int flags = fcntl(descriptor, F_GETFL);
    if (flags < 0 || !(flags & O_NONBLOCK)) {
        return XLINK_INVALID;
    }
    struct termios options;
    if (tcgetattr(descriptor, &options) != 0) {
        return XLINK_IO;
    }
    cfmakeraw(&options);
    options.c_cflag &= (tcflag_t) ~(tcflag_t)(CSTOPB | CRTSCTS);
    options.c_cflag |= CLOCAL | CREAD;
    options.c_iflag &= (tcflag_t) ~(tcflag_t)(IXON | IXOFF | IXANY);
    options.c_cc[VMIN] = 1;
    options.c_cc[VTIME] = 0;
    return cfsetispeed(&options, speed) == 0 &&
                   cfsetospeed(&options, speed) == 0 &&
                   tcsetattr(descriptor, TCSANOW, &options) == 0
               ? XLINK_OK
               : XLINK_IO;
}

xlink_status_t xlink_linux_serial_read(void* context, uint8_t* output,
                                       size_t capacity, size_t* size) {
    int fd = live_descriptor(context);
    if (fd < 0 || !output || !capacity || capacity > (size_t)SSIZE_MAX ||
        !size) {
        return XLINK_INVALID;
    }
    ssize_t received = read(fd, output, capacity);
    if (received <= 0) {
        return received ? report_error() : XLINK_IO;
    }
    *size = (size_t)received;
    return XLINK_OK;
}

xlink_status_t xlink_linux_serial_write(void* context, const uint8_t* data,
                                        size_t size, size_t* written) {
    int fd = live_descriptor(context);
    if (fd < 0 || !data || !size || size > (size_t)SSIZE_MAX || !written) {
        return XLINK_INVALID;
    }
    ssize_t sent = write(fd, data, size);
    if (sent <= 0) {
        return sent ? report_error() : XLINK_IO;
    }
    *written = (size_t)sent;
    return XLINK_OK;
}
