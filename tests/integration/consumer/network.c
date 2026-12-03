/**
 * \file            network.c
 * \brief           Compile and link an installed network consumer
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/network/router.h>

int main(void) {
    return xlink_router_init(NULL, NULL, 0) == XLINK_INVALID ? 0 : 1;
}
