/**
 * \file            system.c
 * \brief           Consume the installed system component
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/runtime/system.h>

int main(void) {
    return xlink_system_state(NULL) == XLINK_SYSTEM_EMPTY ? 0 : 1;
}
