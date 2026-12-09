/**
 * \file            uart_dma.c
 * \brief           Bounded STM32 UART slabs behind the octet COPY contract
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/stm32/uart_dma.h>

#include <string.h>

static bool overlap(const uint8_t* a, size_t size_a, const uint8_t* b,
                    size_t size_b) {
    uintptr_t first = (uintptr_t)a;
    uintptr_t second = (uintptr_t)b;
    if (!size_a || !size_b) {
        return false;
    }
    return first <= second ? second - first < size_a : first - second < size_b;
}

xlink_status_t
xlink_stm32_uart_dma_init(xlink_stm32_uart_dma_t* port,
                          const xlink_stm32_uart_dma_config_t* config) {
    if (!port || !config || !config->ops || !config->ops->fence ||
        (!config->tx_capacity && !config->rx_capacity) ||
        (!!config->tx_capacity != !!config->tx_data) ||
        (!!config->rx_capacity != !!config->rx_data) ||
        (!!config->rx_capacity != !!config->receive)) {
        return XLINK_INVALID;
    }
    if (config->tx_capacity &&
        (!config->ops->start_tx || !config->ops->finish_tx)) {
        return XLINK_INVALID;
    }
    if (port->config) {
        return XLINK_BUSY;
    }
    xlink_stm32_uart_dma_t next = {.config = config};
    if (config->receive) {
        if (!config->ops->start_rx || !config->ops->finish_rx) {
            return XLINK_INVALID;
        }
        const xlink_uart_rx_config_t* rx = config->receive;
        if (overlap(config->rx_data, config->rx_capacity, rx->storage,
                    rx->capacity) ||
            overlap(config->tx_data, config->tx_capacity, rx->storage,
                    rx->capacity) ||
            overlap(config->tx_data, config->tx_capacity, config->rx_data,
                    config->rx_capacity)) {
            return XLINK_INVALID;
        }
        xlink_status_t status = xlink_uart_rx_init(&next.parser, rx);
        if (status != XLINK_OK) {
            return status;
        }
    }
    *port = next;
    return XLINK_OK;
}

static xlink_status_t ready(const xlink_stm32_uart_dma_t* port) {
    if (!port || !port->config) {
        return XLINK_INVALID;
    }
    if (port->calling) {
        return XLINK_BUSY;
    }
    if (port->stopping) {
        return XLINK_DENIED;
    }
    return port->faulted ? XLINK_IO : XLINK_OK;
}

xlink_status_t xlink_stm32_uart_dma_write(void* context, const uint8_t* data,
                                          size_t size, size_t* written) {
    xlink_stm32_uart_dma_t* port = context;
    xlink_status_t status = ready(port);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_stm32_uart_dma_config_t* config = port->config;
    if (!data || !size || !written || !config->tx_capacity ||
        overlap(data, size, config->rx_data, config->rx_capacity)) {
        return XLINK_INVALID;
    }
    if (port->tx_active) {
        return XLINK_BUSY;
    }
    uint16_t amount =
        size < config->tx_capacity ? (uint16_t)size : config->tx_capacity;
    memmove(config->tx_data, data, amount);
    port->calling = true;
    status = config->ops->start_tx(config->context, config->tx_data, amount);
    port->calling = false;
    if (status == XLINK_OK) {
        port->tx_active = true;
        *written = amount;
    } else if (status != XLINK_BUSY) {
        port->faulted = true;
    }
    return status;
}

xlink_status_t xlink_stm32_uart_dma_tx_step(xlink_stm32_uart_dma_t* port) {
    xlink_status_t status = ready(port);
    if (status != XLINK_OK) {
        return status;
    }
    if (!port->tx_active) {
        return XLINK_NOT_FOUND;
    }
    port->calling = true;
    status = port->config->ops->finish_tx(port->config->context);
    port->calling = false;
    if (status == XLINK_OK) {
        port->tx_active = false;
    } else if (status != XLINK_BUSY) {
        port->faulted = true;
    }
    return status;
}

static xlink_status_t rx_progress(xlink_stm32_uart_dma_t* port, uint64_t now_us,
                                  size_t budget, size_t* consumed) {
    const xlink_stm32_uart_dma_config_t* config = port->config;
    if (port->rx_active) {
        uint16_t received = 0;
        uint64_t first_us = port->rx_first_us;
        xlink_status_t status =
            config->ops->finish_rx(config->context, &received, &first_us);
        if (status != XLINK_OK) {
            port->faulted = status != XLINK_BUSY;
            return status;
        }
        port->rx_active = false;
        if (received > config->rx_capacity || first_us < port->rx_first_us ||
            first_us > now_us) {
            port->faulted = true;
            return XLINK_CORRUPT;
        }
        port->rx_size = received;
        port->rx_offset = 0;
        port->rx_first_us = first_us;
        if (!received) {
            return XLINK_NOT_FOUND;
        }
    }
    if (port->rx_offset < port->rx_size || port->rx_blocked) {
        size_t remaining = port->rx_size - port->rx_offset;
        size_t amount = remaining < budget ? remaining : budget;
        xlink_status_t status =
            xlink_uart_rx_feed(&port->parser, config->rx_data + port->rx_offset,
                               amount, port->rx_first_us, now_us, consumed);
        port->rx_offset += (uint16_t)*consumed;
        port->rx_blocked = status == XLINK_BUSY;
        return status;
    }
    xlink_status_t status = config->ops->start_rx(
        config->context, config->rx_data, config->rx_capacity);
    if (status == XLINK_OK) {
        port->rx_active = true;
        port->rx_first_us = now_us;
    } else if (status != XLINK_BUSY) {
        port->faulted = true;
    }
    return status;
}

xlink_status_t xlink_stm32_uart_dma_rx_step(xlink_stm32_uart_dma_t* port,
                                            uint64_t now_us, size_t budget,
                                            size_t* consumed) {
    xlink_status_t status = ready(port);
    if (status != XLINK_OK) {
        return status;
    }
    if (!consumed || !port->config->rx_capacity || now_us < port->now_us) {
        return XLINK_INVALID;
    }
    *consumed = 0;
    if (!budget) {
        return XLINK_NOT_FOUND;
    }
    port->now_us = now_us;
    port->calling = true;
    status = rx_progress(port, now_us, budget, consumed);
    port->calling = false;
    return status;
}

xlink_status_t xlink_stm32_uart_dma_stop(xlink_stm32_uart_dma_t* port) {
    if (!port || !port->config) {
        return XLINK_INVALID;
    }
    if (port->calling) {
        return XLINK_BUSY;
    }
    port->stopping = true;
    port->calling = true;
    xlink_status_t status = port->config->ops->fence(port->config->context);
    port->calling = false;
    if (status == XLINK_OK) {
        *port = (xlink_stm32_uart_dma_t){0};
    }
    return status;
}
