/**
 * \file            can.c
 * \brief           Bound STM32 hardware commitment to one CAN frame
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/stm32/can.h>

xlink_status_t xlink_stm32_can_init(xlink_stm32_can_t* port,
                                    const xlink_stm32_can_config_t* config) {
    if (!port || !config || !config->ops || !config->generation ||
        !config->ops->submit || !config->ops->inspect ||
        !config->ops->receive || !config->ops->fence) {
        return XLINK_INVALID;
    }
    if (port->config) {
        return XLINK_BUSY;
    }
    if (config->generation <= port->generation) {
        return XLINK_DENIED;
    }
    *port =
        (xlink_stm32_can_t){.config = config, .generation = config->generation};
    return XLINK_OK;
}

xlink_transport_offer_t
xlink_stm32_can_offer(void* context, const xlink_transport_frame_t* frame,
                      xlink_transport_ticket_t ticket) {
    xlink_stm32_can_t* port = context;
    if (!port || !port->config || port->stopping || port->bus_off || !frame) {
        return XLINK_TRANSPORT_FAILED;
    }
    bool fd = (frame->flags & XLINK_TRANSPORT_FD) != 0U;
    uint8_t mtu = fd ? XLINK_TRANSPORT_FD_MTU : XLINK_TRANSPORT_CLASSIC_MTU;
    if ((fd && !port->config->fd) || !xlink_transport_frame_valid(frame, mtu)) {
        return XLINK_TRANSPORT_FAILED;
    }
    if (port->calling || port->outstanding) {
        return XLINK_TRANSPORT_BUSY;
    }
    port->calling = true;
    xlink_status_t status =
        port->config->ops->submit(port->config->context, frame);
    port->calling = false;
    if (status == XLINK_OK) {
        port->ticket = ticket;
        port->outstanding = true;
        return XLINK_TRANSPORT_COPIED;
    }
    return status == XLINK_BUSY ? XLINK_TRANSPORT_BUSY : XLINK_TRANSPORT_FAILED;
}

xlink_status_t xlink_stm32_can_poll(xlink_stm32_can_t* port,
                                    xlink_stm32_can_event_t* event,
                                    bool* bus_off) {
    if (!port || !port->config || !event || !bus_off) {
        return XLINK_INVALID;
    }
    if (port->calling) {
        return XLINK_BUSY;
    }
    xlink_stm32_can_tx_state_t state = XLINK_STM32_CAN_RETIRED;
    if (!port->fenced) {
        bool off = false;
        port->calling = true;
        xlink_status_t status =
            port->config->ops->inspect(port->config->context, &state, &off);
        port->calling = false;
        if (status != XLINK_OK) {
            return status;
        }
        port->bus_off = port->bus_off || off;
        if (port->outstanding && state != XLINK_STM32_CAN_PENDING &&
            state != XLINK_STM32_CAN_SENT && state != XLINK_STM32_CAN_ABORTED &&
            state != XLINK_STM32_CAN_FAILED) {
            return XLINK_CORRUPT;
        }
    }
    *bus_off = port->bus_off;
    if (!port->outstanding || state == XLINK_STM32_CAN_PENDING) {
        return XLINK_NOT_FOUND;
    }
    *event = (xlink_stm32_can_event_t){
        .ticket = port->ticket, .generation = port->generation, .state = state};
    port->outstanding = false;
    return XLINK_OK;
}

xlink_status_t xlink_stm32_can_read(xlink_stm32_can_t* port, uint8_t* storage,
                                    xlink_transport_frame_t* frame) {
    if (!port || !port->config || !storage || !frame) {
        return XLINK_INVALID;
    }
    if (port->stopping || port->bus_off) {
        return XLINK_DENIED;
    }
    if (port->calling) {
        return XLINK_BUSY;
    }
    xlink_transport_frame_t view = {0};
    port->calling = true;
    xlink_status_t status =
        port->config->ops->receive(port->config->context, storage, &view);
    port->calling = false;
    if (status != XLINK_OK) {
        return status;
    }
    bool fd = (view.flags & XLINK_TRANSPORT_FD) != 0U;
    uint8_t mtu = fd ? XLINK_TRANSPORT_FD_MTU : XLINK_TRANSPORT_CLASSIC_MTU;
    if ((fd && !port->config->fd) || view.data != storage ||
        !xlink_transport_frame_valid(&view, mtu)) {
        return XLINK_CORRUPT;
    }
    *frame = view;
    return XLINK_OK;
}

xlink_status_t xlink_stm32_can_stop(xlink_stm32_can_t* port) {
    if (!port || !port->config) {
        return XLINK_INVALID;
    }
    if (port->calling) {
        return XLINK_BUSY;
    }
    port->stopping = true;
    if (!port->fenced) {
        port->calling = true;
        xlink_status_t status = port->config->ops->fence(port->config->context);
        port->calling = false;
        if (status != XLINK_OK) {
            return status;
        }
        port->fenced = true;
    }
    if (port->outstanding) {
        return XLINK_BUSY;
    }
    *port = (xlink_stm32_can_t){.generation = port->generation};
    return XLINK_OK;
}
