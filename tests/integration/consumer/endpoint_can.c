/**
 * \file            endpoint_can.c
 * \brief           Consume the endpoint bridge from standalone C or C++
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/bindings/can/endpoint.h>

int main(void) {
    static xlink_transport_endpoint_t endpoint;
    return xlink_transport_endpoint_init(&endpoint, NULL, 0, NULL, 0) ==
                   XLINK_INVALID
               ? 0
               : 1;
}
