/**
 * \file            main.c
 * \brief           Commission a remote parameter across a routed path
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../files.h"
#include "config.h"
#include <stdio.h>
#include <string.h>

static bool read_wire(const char* path, robot_config_wire_t* wire) {
    return robot_read_file(path, wire->bytes, sizeof(wire->bytes), &wire->size);
}

static bool decimal(const char* text, uint32_t max, uint32_t* out) {
    uint32_t value = 0;
    if (!*text) {
        return false;
    }
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(*text - '0');
        if (value > (max - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
    }
    *out = value;
    return true;
}

int main(int argc, char** argv) {
    uint32_t limit = CONFIG_LIMIT_DEFAULT;
    robot_config_wire_t request, response;
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "request") == 0 &&
        (argc == 3 || decimal(argv[3], CONFIG_LIMIT_MAX, &limit)) &&
        robot_config_request((uint16_t)limit, CONFIG_DEADLINE_US, &request) &&
        robot_write_file(argv[2], request.bytes, request.size)) {
        return 0;
    }
    if ((argc == 2 || argc == 3) && strcmp(argv[1], "client") == 0 &&
        (argc == 2 || decimal(argv[2], CONFIG_LIMIT_MAX, &limit)) &&
        robot_config_client((uint16_t)limit)) {
        return 0;
    }
    if ((argc == 4 || argc == 5) && strcmp(argv[1], "serve") == 0) {
        robot_config_wire_t retry;
        if (read_wire(argv[2], &request) &&
            (argc == 4 || read_wire(argv[4], &retry)) &&
            robot_config_serve(&request, argc == 4 ? &request : &retry,
                               &response) &&
            robot_write_file(argv[3], response.bytes, response.size)) {
            printf(
                "config server writes=1 dropped=1 full=1 replays=1 "
                "first_ingress_us=%u retry_ingress_us=%u reply_ingress_us=%u\n",
                (unsigned)ROBOT_RPC_HANDOFF_SLOT_US,
                (unsigned)CONFIG_RETRY_INGRESS_US, (unsigned)CONFIG_REPLY_US);
            return 0;
        }
    }
    if ((argc == 4 || argc == 5) && strcmp(argv[1], "verify") == 0) {
        uint32_t now_us = CONFIG_REPLY_US;
        xlink_canonical_record_t confirmation;
        if ((argc == 4 || decimal(argv[4], UINT32_MAX, &now_us)) &&
            read_wire(argv[2], &request) && read_wire(argv[3], &response) &&
            robot_config_verify(&request, &response, now_us) &&
            xlink_canonical_decode(response.bytes, response.size,
                                   &confirmation) == XLINK_OK) {
            printf("config verified completions=1 limit=%u\n",
                   (unsigned)robot_config_value(confirmation.payload));
            return 0;
        }
    }
    fputs("config: request OUTPUT [LIMIT] | serve INPUT OUTPUT [RETRY] | "
          "verify REQUEST RESPONSE [NOW_US] | client [LIMIT]\n",
          stderr);
    return 1;
}
