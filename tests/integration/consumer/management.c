/**
 * \file            management.c
 * \brief           Compile and link an installed management consumer
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/management/snapshot.h>

int main(void) {
    return xlink_management_init(NULL, NULL, 0) == XLINK_INVALID ? 0 : 1;
}
