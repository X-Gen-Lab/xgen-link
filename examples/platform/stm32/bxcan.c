/**
 * \file            bxcan.c
 * \brief           STM32F407 bxCAN mailbox, IRQ fence and FIFO handoff
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "device.h"

static xlink_status_t submit(void* context,
                             const xlink_transport_frame_t* frame) {
    xlink_example_can_t* device = context;
    CAN_TypeDef* can = device->registers;
    const uint32_t empty = CAN_TSR_TME0 | CAN_TSR_TME1 | CAN_TSR_TME2;
    if ((can->ESR & CAN_ESR_BOFF) || (can->MSR & CAN_MSR_INAK) ||
        (frame->flags & XLINK_TRANSPORT_FD)) {
        return XLINK_IO;
    }
    if (!(can->MCR & CAN_MCR_NART)) {
        return XLINK_DENIED;
    }
    if ((can->TSR & empty) != empty) {
        return XLINK_BUSY;
    }
    can->TSR = CAN_TSR_RQCP0;
    CAN_TxMailBox_TypeDef* box = &can->sTxMailBox[0];
    box->TDTR = frame->size;
    box->TDLR = xlink_example_pack(frame->data, frame->size, 0U);
    box->TDHR = xlink_example_pack(frame->data, frame->size, 4U);
    box->TIR =
        (frame->can_id << CAN_TI0R_EXID_Pos) | CAN_TI0R_IDE | CAN_TI0R_TXRQ;
    device->submitted = true;
    return XLINK_OK;
}

static xlink_status_t inspect(void* context, xlink_stm32_can_tx_state_t* state,
                              bool* bus_off) {
    xlink_example_can_t* device = context;
    CAN_TypeDef* can = device->registers;
    *bus_off = (can->ESR & CAN_ESR_BOFF) != 0U;
    if (!device->submitted) {
        *state = XLINK_STM32_CAN_IDLE;
        return XLINK_OK;
    }
    uint32_t status = can->TSR;
    if (!(status & CAN_TSR_RQCP0)) {
        *state = XLINK_STM32_CAN_PENDING;
        return XLINK_OK;
    }
    if (status & CAN_TSR_TXOK0) {
        *state = XLINK_STM32_CAN_SENT;
    } else if (status & (CAN_TSR_TERR0 | CAN_TSR_ALST0)) {
        *state = XLINK_STM32_CAN_FAILED;
    } else {
        *state = XLINK_STM32_CAN_ABORTED;
    }
    can->TSR = CAN_TSR_RQCP0;
    device->submitted = false;
    return XLINK_OK;
}

static xlink_status_t receive(void* context, uint8_t* storage,
                              xlink_transport_frame_t* frame) {
    xlink_example_can_t* device = context;
    CAN_TypeDef* can = device->registers;
    uint32_t status = can->RF0R;
    if (status & CAN_RF0R_FOVR0) {
        can->RF0R = CAN_RF0R_FOVR0;
        return XLINK_IO;
    }
    if (!(status & CAN_RF0R_FMP0)) {
        return XLINK_NOT_FOUND;
    }
    const CAN_FIFOMailBox_TypeDef* box = &can->sFIFOMailBox[0];
    uint32_t id = box->RIR;
    uint8_t size = (uint8_t)(box->RDTR & CAN_RDT0R_DLC);
    if ((id & (CAN_RI0R_IDE | CAN_RI0R_RTR)) != CAN_RI0R_IDE ||
        size > XLINK_TRANSPORT_CLASSIC_MTU) {
        can->RF0R = CAN_RF0R_RFOM0;
        return XLINK_CORRUPT;
    }
    xlink_example_unpack(storage, size, 0U, box->RDLR);
    xlink_example_unpack(storage, size, 4U, box->RDHR);
    can->RF0R = CAN_RF0R_RFOM0;
    *frame = (xlink_transport_frame_t){.can_id = id >> CAN_RI0R_EXID_Pos,
                                       .data = storage,
                                       .size = size,
                                       .flags = XLINK_TRANSPORT_EXTENDED};
    return XLINK_OK;
}

static xlink_status_t fence(void* context) {
    xlink_example_can_t* device = context;
    CAN_TypeDef* can = device->registers;
    can->IER = 0;
    xlink_status_t status = device->fence_irq(device->context);
    if (status != XLINK_OK) {
        return status;
    }
    const uint32_t empty = CAN_TSR_TME0 | CAN_TSR_TME1 | CAN_TSR_TME2;
    if ((can->TSR & empty) != empty) {
        can->TSR = CAN_TSR_ABRQ0 | CAN_TSR_ABRQ1 | CAN_TSR_ABRQ2;
        return XLINK_BUSY;
    }
    can->MCR = (can->MCR & ~(uint32_t)CAN_MCR_SLEEP) | CAN_MCR_INRQ;
    if (!(can->MSR & CAN_MSR_INAK)) {
        return XLINK_BUSY;
    }
    if (can->RF0R & CAN_RF0R_FMP0) {
        can->RF0R = CAN_RF0R_RFOM0;
        return XLINK_BUSY;
    }
    if (can->RF1R & CAN_RF1R_FMP1) {
        can->RF1R = CAN_RF1R_RFOM1;
        return XLINK_BUSY;
    }
    can->RF0R = CAN_RF0R_FOVR0;
    can->RF1R = CAN_RF1R_FOVR1;
    can->TSR = CAN_TSR_RQCP0 | CAN_TSR_RQCP1 | CAN_TSR_RQCP2;
    device->submitted = false;
    return XLINK_OK;
}

const xlink_stm32_can_ops_t xlink_example_can_ops = {
    .submit = submit, .inspect = inspect, .receive = receive, .fence = fence};
