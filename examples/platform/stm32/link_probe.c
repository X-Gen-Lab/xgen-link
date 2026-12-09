/**
 * \file            link_probe.c
 * \brief           Link real providers without invoking unconfigured hardware
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "device.h"

static xlink_stm32_can_t s_can;
static xlink_stm32_uart_dma_t s_uart;
static uint8_t s_tx_slab[32];
static xlink_example_can_t s_can_device;
static xlink_example_uart_t s_uart_device;

int main(void) {
    static const xlink_stm32_can_config_t can = {
        .ops = &xlink_example_can_ops,
        .context = &s_can_device,
        .generation = 1,
#if defined(STM32G474xx)
        .fd = true,
#endif
    };
    static const xlink_stm32_uart_dma_config_t uart = {
        .ops = &xlink_example_uart_ops,
        .context = &s_uart_device,
        .tx_data = s_tx_slab,
        .tx_capacity = sizeof(s_tx_slab)};
    /* Both initializers bind software only. No unconfigured MMIO is accessed.
     */
    if (xlink_stm32_can_init(&s_can, &can) != XLINK_OK ||
        xlink_stm32_uart_dma_init(&s_uart, &uart) != XLINK_OK) {
        return 1;
    }
    return 0;
}
