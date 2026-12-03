/**
 * \file            gateway.c
 * \brief           Compile and link an installed gateway consumer
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/network/gateway.h>

int main(void) {
    return xlink_gateway_init(NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
