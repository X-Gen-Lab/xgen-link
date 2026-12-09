/**
 * \file            rs485.c
 * \brief           Bounded UART over a half-duplex direction controller
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/rs485/rs485.h>

enum { RECEIVE, SEND, DRAIN, RELEASE, RECEIVE_GUARD, FAULT };

xlink_status_t xlink_rs485_init(xlink_rs485_t* bus,
                                const xlink_rs485_config_t* config) {
    if (!bus || !config || !config->direction || !config->drained) {
        return XLINK_INVALID;
    }
    if (bus->config) {
        return XLINK_BUSY;
    }
    xlink_status_t status = xlink_uart_tx_init(&bus->uart, &config->uart);
    if (status == XLINK_OK) {
        bus->config = config;
    }
    return status;
}

xlink_status_t xlink_rs485_submit(void* context, const xlink_record_t* record,
                                  uint64_t now_us) {
    xlink_rs485_t* bus = context;
    if (!bus || !bus->config || now_us < bus->now_us) {
        return XLINK_INVALID;
    }
    if (bus->closing) {
        return XLINK_CANCELLED;
    }
    if (bus->phase == FAULT) {
        return XLINK_IO;
    }
    if (bus->calling || bus->phase != RECEIVE) {
        return XLINK_BUSY;
    }
    bus->now_us = now_us;
    xlink_status_t status = xlink_uart_tx_submit(&bus->uart, record, now_us);
    if (status == XLINK_OK) {
        bus->until_us = record->deadline_us;
    }
    return status;
}

static xlink_status_t direction(xlink_rs485_t* bus, bool transmit) {
    uint32_t delay =
        transmit ? bus->config->enable_us : bus->config->receive_us;
    if (bus->now_us > UINT64_MAX - delay) {
        return XLINK_EXHAUSTED;
    }
    bus->calling = true;
    xlink_status_t status =
        bus->config->direction(bus->config->context, transmit);
    bus->calling = false;
    if (status == XLINK_OK) {
        bus->until_us = bus->now_us + delay;
        bus->phase = transmit ? SEND : (delay ? RECEIVE_GUARD : RECEIVE);
    } else if (status != XLINK_BUSY) {
        bus->phase = FAULT;
    }
    return status;
}

static xlink_status_t send(xlink_rs485_t* bus) {
    if (bus->now_us < bus->until_us) {
        return XLINK_BUSY;
    }
    bus->calling = true;
    xlink_status_t status = xlink_uart_tx_step(&bus->uart, bus->now_us);
    bus->calling = false;
    if (!xlink_uart_tx_pending(&bus->uart)) {
        bus->phase = DRAIN;
    }
    return status == XLINK_NOT_FOUND ? XLINK_OK : status;
}

static xlink_status_t drain(xlink_rs485_t* bus) {
    uint32_t delay = bus->config->hold_us;
    if (bus->now_us > UINT64_MAX - delay) {
        return XLINK_EXHAUSTED;
    }
    bus->calling = true;
    xlink_status_t status = bus->config->drained(bus->config->context);
    bus->calling = false;
    if (status == XLINK_OK) {
        bus->until_us = bus->now_us + delay;
        bus->phase = RELEASE;
    }
    return status;
}

xlink_status_t xlink_rs485_step(xlink_rs485_t* bus, uint64_t now_us) {
    if (!bus || !bus->config || now_us < bus->now_us) {
        return XLINK_INVALID;
    }
    if (bus->calling) {
        return XLINK_BUSY;
    }
    bus->now_us = now_us;
    switch (bus->phase) {
        case RECEIVE:
            if (!xlink_uart_tx_pending(&bus->uart)) {
                return XLINK_NOT_FOUND;
            }
            if (now_us >= bus->until_us) {
                xlink_uart_tx_cancel(&bus->uart);
                return XLINK_TIMEOUT;
            }
            return direction(bus, true);
        case SEND:
            return send(bus);
        case DRAIN:
            return drain(bus);
        case RELEASE:
            return now_us < bus->until_us ? XLINK_BUSY : direction(bus, false);
        case RECEIVE_GUARD:
            if (now_us < bus->until_us) {
                return XLINK_BUSY;
            }
            bus->phase = RECEIVE;
            return XLINK_OK;
        default:
            return XLINK_IO;
    }
}

bool xlink_rs485_rx_enabled(const xlink_rs485_t* bus) {
    return bus && bus->config && bus->phase == RECEIVE && !bus->closing &&
           !bus->calling;
}

xlink_status_t xlink_rs485_stop(xlink_rs485_t* bus, uint64_t now_us) {
    if (!bus || !bus->config || now_us < bus->now_us) {
        return XLINK_INVALID;
    }
    if (bus->calling) {
        return XLINK_BUSY;
    }
    if (!bus->closing) {
        bus->closing = true;
        xlink_uart_tx_cancel(&bus->uart);
    }
    if (bus->phase != RECEIVE) {
        xlink_status_t status = xlink_rs485_step(bus, now_us);
        if (status != XLINK_OK) {
            return status;
        }
        if (bus->phase != RECEIVE) {
            return XLINK_BUSY;
        }
    }
    xlink_status_t status = xlink_uart_tx_deinit(&bus->uart);
    if (status == XLINK_OK) {
        *bus = (xlink_rs485_t){0};
    }
    return status;
}

xlink_status_t xlink_rs485_discard(xlink_rs485_t* bus,
                                   const xlink_rs485_isolation_t* proof) {
    if (!bus || !bus->config) {
        return XLINK_INVALID;
    }
    if (bus->calling) {
        return XLINK_BUSY;
    }
    if (!proof || !proof->driver_disabled) {
        return XLINK_DENIED;
    }
    xlink_status_t status = xlink_uart_tx_discard(&bus->uart, &proof->uart);
    if (status == XLINK_OK) {
        *bus = (xlink_rs485_t){0};
    }
    return status;
}
