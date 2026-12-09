/**
 * \file            stm32_can.c
 * \brief           Consume the installed stm32 can component
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/ports/stm32/can.h>

int main(void) {
    return xlink_stm32_can_init(NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
