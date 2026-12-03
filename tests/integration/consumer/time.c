/**
 * \file            time.c
 * \brief           Compile and link an installed time consumer
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/time/clock.h>

int main(void) {
    return xlink_time_check_credential(NULL, 0, 1) == XLINK_INVALID ? 0 : 1;
}
