/**
 * \file            runtime.c
 * \brief           Consume the static runtime from an installed SDK
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/xlink.h>

int main(void) {
    static xlink_t runtime;
    return xlink_init(&runtime, NULL) == XLINK_INVALID ? 0 : 1;
}
