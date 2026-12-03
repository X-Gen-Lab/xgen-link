/**
 * \file            security.c
 * \brief           Compile and link an installed security consumer
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/security/session.h>

int main(void) {
    return xlink_security_rx_init(NULL, NULL, 8) == XLINK_INVALID ? 0 : 1;
}
