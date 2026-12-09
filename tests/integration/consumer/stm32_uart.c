/**
 * \file            stm32_uart.c
 * \brief           Consume the installed stm32 uart component
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/ports/stm32/uart_dma.h>

int main(void) {
    return xlink_stm32_uart_dma_init(NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
