/**
 * \file            security_linux.c
 * \brief           Compile and link an installed security_linux consumer
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/ports/linux/security.h>

int main(void) {
    return xlink_linux_aead_init(NULL, NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
