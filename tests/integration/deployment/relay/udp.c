/**
 * \file            udp.c
 * \brief           Check peer filtering, datagram boundaries and empty credit
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "links.h"

#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(void) {
    ref_pair_t pair = {{-1, -1}};
    ref_record_t out = {.bytes = {42}, .size = 1};
    uint8_t bytes[ROBOT_RECORD_CAPACITY + 1] = {17};
    if (!ref_udp_open(&pair) || ref_udp_read(pair.fd[1], &out) != XLINK_BUSY ||
        ref_udp_write(pair.fd[0], bytes, sizeof(bytes)) != XLINK_NO_SPACE ||
        send(pair.fd[0], bytes, sizeof(bytes), 0) != (ssize_t)sizeof(bytes) ||
        ref_udp_read(pair.fd[1], &out) != XLINK_NO_SPACE ||
        send(pair.fd[0], bytes, 0, 0) != 0 ||
        ref_udp_read(pair.fd[1], &out) != XLINK_CORRUPT || out.size != 1 ||
        out.bytes[0] != 42) {
        return 1;
    }
    struct sockaddr_in target;
    socklen_t length = sizeof(target);
    int other = socket(AF_INET, SOCK_DGRAM, 0);
    if (other < 0 ||
        getsockname(pair.fd[1], (struct sockaddr*)&target, &length) != 0 ||
        sendto(other, bytes, 1, 0, (const struct sockaddr*)&target, length) !=
            1 ||
        close(other) != 0 || ref_udp_read(pair.fd[1], &out) != XLINK_BUSY ||
        ref_udp_write(pair.fd[0], bytes, ROBOT_RECORD_CAPACITY) != XLINK_OK ||
        ref_udp_read(pair.fd[1], &out) != XLINK_OK ||
        out.size != ROBOT_RECORD_CAPACITY ||
        memcmp(out.bytes, bytes, ROBOT_RECORD_CAPACITY) != 0) {
        return 2;
    }
    return ref_pair_close(&pair) && ref_pair_close(&pair) ? 0 : 3;
}
