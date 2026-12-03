/**
 * \file            datagram.c
 * \brief           Bounded datagram and fixed-width SPI exchanges
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings.h>

#include "link_crc.h"
#include <string.h>

xlink_status_t xlink_datagram_send(void* adapter, uint32_t next_hop,
                                   const uint8_t* packet, size_t size,
                                   uint8_t priority) {
    xlink_datagram_t* port = adapter;
    if (port == NULL || port->mtu == 0U || port->write == NULL ||
        packet == NULL || size == 0U || priority > 7U) {
        return XLINK_INVALID;
    }
    if (size > port->mtu) {
        return XLINK_NO_SPACE;
    }
    return port->write(port->context, next_hop, packet, size, priority);
}

xlink_status_t xlink_datagram_input(size_t mtu, uint32_t neighbor,
                                    const uint8_t* packet, size_t size,
                                    xlink_link_receive_fn receive,
                                    void* context) {
    if (mtu == 0U || packet == NULL || size == 0U || receive == NULL) {
        return XLINK_INVALID;
    }
    if (size > mtu) {
        return XLINK_NO_SPACE;
    }
    return receive(context, neighbor, packet, size);
}

size_t xlink_ble_att_capacity(uint16_t negotiated_att_mtu) {
    /* Attribute values are limited to 512 octets even with a larger ATT MTU. */
    if (negotiated_att_mtu < 23U || negotiated_att_mtu > 517U) {
        return 0;
    }
    size_t size = (size_t)negotiated_att_mtu - 3U;
    return size < 512U ? size : 512U;
}

xlink_status_t xlink_spi_encode(const uint8_t* packet, size_t size,
                                uint8_t* transaction, size_t transaction_size) {
    if ((packet == NULL && size != 0U) || transaction == NULL ||
        size > UINT16_MAX) {
        return XLINK_INVALID;
    }
    if (transaction_size < 4U || size > transaction_size - 4U) {
        return XLINK_NO_SPACE;
    }
    transaction[0] = (uint8_t)size;
    transaction[1] = (uint8_t)(size >> 8U);
    if (size != 0U) {
        memcpy(transaction + 2U, packet, size);
    }
    uint16_t crc = link_crc16(transaction, size + 2U);
    transaction[size + 2U] = (uint8_t)crc;
    transaction[size + 3U] = (uint8_t)(crc >> 8U);
    memset(transaction + size + 4U, 0, transaction_size - size - 4U);
    return XLINK_OK;
}

xlink_status_t xlink_spi_input(size_t mtu, uint32_t neighbor,
                               const uint8_t* transaction, size_t size,
                               xlink_link_receive_fn receive, void* context) {
    if (mtu == 0U || transaction == NULL || receive == NULL) {
        return XLINK_INVALID;
    }
    if (size < 4U) {
        return XLINK_CORRUPT;
    }
    size_t len = transaction[0] | ((uint16_t)transaction[1] << 8U);
    if (len > size - 4U) {
        return XLINK_CORRUPT;
    }
    if (len > mtu) {
        return XLINK_NO_SPACE;
    }
    uint16_t crc = link_crc16(transaction, len + 2U);
    if (transaction[len + 2U] != (uint8_t)crc ||
        transaction[len + 3U] != (uint8_t)(crc >> 8U)) {
        return XLINK_CORRUPT;
    }
    for (size_t i = len + 4U; i < size; ++i) {
        if (transaction[i] != 0U) {
            return XLINK_CORRUPT;
        }
    }
    return len == 0U ? XLINK_OK
                     : receive(context, neighbor, transaction + 2U, len);
}

xlink_status_t xlink_lora_init(xlink_lora_t* radio,
                               const xlink_datagram_t* bearer,
                               uint32_t (*clock_ms)(void*), void* clock_context,
                               uint16_t duty_permyriad) {
    if (radio == NULL || bearer == NULL || bearer->write == NULL ||
        bearer->mtu == 0U || clock_ms == NULL || duty_permyriad == 0U ||
        duty_permyriad > 10000U) {
        return XLINK_INVALID;
    }
    *radio = (xlink_lora_t){.bearer = *bearer,
                            .clock_ms = clock_ms,
                            .clock_context = clock_context,
                            .duty_permyriad = duty_permyriad};
    return XLINK_OK;
}

xlink_status_t xlink_lora_send(void* adapter, uint32_t next_hop,
                               const uint8_t* packet, size_t size,
                               uint8_t priority) {
    xlink_lora_t* radio = adapter;
    if (radio == NULL || packet == NULL || size == 0U || priority > 7U) {
        return XLINK_INVALID;
    }
    if (radio->on_air ||
        radio->clock_ms(radio->clock_context) - radio->ended_ms <
            radio->quiet_ms) {
        return XLINK_BUSY;
    }
    xlink_status_t status =
        xlink_datagram_send(&radio->bearer, next_hop, packet, size, priority);
    if (status == XLINK_OK) {
        radio->on_air = true;
    }
    return status;
}

xlink_status_t xlink_lora_complete(xlink_lora_t* radio, uint32_t airtime_ms) {
    if (radio == NULL || !radio->on_air) {
        return XLINK_INVALID;
    }
    uint16_t duty = radio->duty_permyriad;
    /* Round radio airtime up so a coarse board clock cannot shorten off time.
     */
    uint64_t wait = ((uint64_t)airtime_ms * (10000U - duty) + duty - 1U) / duty;
    if (wait >= UINT32_C(0x80000000)) {
        return XLINK_NO_SPACE;
    }
    radio->quiet_ms = (uint32_t)wait;
    radio->ended_ms = radio->clock_ms(radio->clock_context);
    radio->on_air = false;
    return XLINK_OK;
}
