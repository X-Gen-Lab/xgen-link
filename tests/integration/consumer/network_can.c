/**
 * \file            network_can.c
 * \brief           Compile and link an installed network_can consumer
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/network.h>

int main(void) {
    return xlink_network_can_accept(NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
