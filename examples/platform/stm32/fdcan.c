/**
 * \file            fdcan.c
 * \brief           STM32G474 FDCAN fixed message RAM and hardware terminal
 * events \author          X-Gen Lab \version         4.0.0 \date 2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "device.h"

/* RM0440 message RAM layout per G4 instance. Addressing is in 32-bit words.
 * The product selects the instance's slice and reserves it exclusively. */
enum {
    STANDARD_FILTER_WORDS = 28,
    EXTENDED_FILTER_WORDS = 8 * 2,
    ELEMENT_WORDS = 2 + 64 / 4,
    FIFO_ELEMENTS = 3,
    TX_EVENT_WORDS = 3 * 2,
    RX_FIFO0 = STANDARD_FILTER_WORDS + EXTENDED_FILTER_WORDS,
    TX_EVENT_FIFO = RX_FIFO0 + 2 * FIFO_ELEMENTS * ELEMENT_WORDS,
    TX_FIFO = TX_EVENT_FIFO + TX_EVENT_WORDS,
    RTR_SHIFT = 29,
    XTD_SHIFT = 30,
    DLC_SHIFT = 16,
    BRS_SHIFT = 20,
    FD_SHIFT = 21,
    EVENT_TYPE_SHIFT = 22,
    EVENT_REQUEST_SHIFT = 23,
    MARKER_SHIFT = 24
};

static uint8_t payload_size(unsigned dlc) {
    if (dlc <= 8U) {
        return (uint8_t)dlc;
    }
    if (dlc <= 12U) {
        return (uint8_t)((dlc - 6U) * 4U);
    }
    return (uint8_t)((dlc - 11U) * 16U);
}

static xlink_status_t submit(void* context,
                             const xlink_transport_frame_t* frame) {
    xlink_example_can_t* device = context;
    FDCAN_GlobalTypeDef* can = device->registers;
    bool fd = (frame->flags & XLINK_TRANSPORT_FD) != 0U;
    uint32_t ctl = can->CCCR;
    if ((can->PSR & FDCAN_PSR_BO) || (ctl & FDCAN_CCCR_INIT) ||
        (fd && (!(ctl & FDCAN_CCCR_FDOE) ||
                (device->bit_rate_switching && !(ctl & FDCAN_CCCR_BRSE))))) {
        return XLINK_IO;
    }
    if (!(ctl & FDCAN_CCCR_DAR)) {
        return XLINK_DENIED;
    }
    if (can->TXEFS & (FDCAN_TXEFS_EFFL | FDCAN_TXEFS_TEFL)) {
        return XLINK_IO;
    }
    uint32_t fifo = can->TXFQS;
    if (can->TXBRP || (fifo & FDCAN_TXFQS_TFQF) ||
        (fifo & FDCAN_TXFQS_TFFL) != FIFO_ELEMENTS) {
        return XLINK_BUSY;
    }
    unsigned index = (fifo & FDCAN_TXFQS_TFQPI) >> FDCAN_TXFQS_TFQPI_Pos;
    unsigned dlc = frame->size;
    if (fd && dlc > 8U) {
        for (dlc = 9U; dlc < 16U && payload_size(dlc) != frame->size; ++dlc) {
        }
    }
    if (index >= FIFO_ELEMENTS || dlc >= 16U) {
        return XLINK_CORRUPT;
    }
    volatile uint32_t* box =
        device->message_ram + TX_FIFO + index * ELEMENT_WORDS;
    box[0] = (UINT32_C(1) << XTD_SHIFT) | frame->can_id;
    ++device->marker;
    box[1] = ((uint32_t)device->marker << MARKER_SHIFT) |
             (UINT32_C(1) << EVENT_REQUEST_SHIFT) | (dlc << DLC_SHIFT) |
             ((uint32_t)fd << FD_SHIFT) |
             ((uint32_t)(fd && device->bit_rate_switching) << BRS_SHIFT);
    for (unsigned offset = 0; offset < frame->size; offset += 4U) {
        box[2U + offset / 4U] =
            xlink_example_pack(frame->data, frame->size, offset);
    }
    /* Buffers are exclusive and the event FIFO is empty. Clear old terminal
     * IRQ status before publishing the new marker and RAM element. */
    can->IR = FDCAN_IR_TEFN | FDCAN_IR_TCF;
    __DSB();
    device->tx_mask = UINT32_C(1) << index;
    can->TXBAR = device->tx_mask;
    __DSB();
    return XLINK_OK;
}

static xlink_status_t inspect(void* context, xlink_stm32_can_tx_state_t* state,
                              bool* bus_off) {
    xlink_example_can_t* device = context;
    FDCAN_GlobalTypeDef* can = device->registers;
    *bus_off = (can->PSR & FDCAN_PSR_BO) != 0U;
    uint32_t mask = device->tx_mask;
    uint32_t events = can->TXEFS;
    if (events & FDCAN_TXEFS_TEFL) {
        return XLINK_IO;
    }
    if (!mask) {
        *state = XLINK_STM32_CAN_IDLE;
        return XLINK_OK;
    }
    if (events & FDCAN_TXEFS_EFFL) {
        unsigned index = (events & FDCAN_TXEFS_EFGI) >> FDCAN_TXEFS_EFGI_Pos;
        if (index >= FIFO_ELEMENTS) {
            return XLINK_CORRUPT;
        }
        uint32_t attributes =
            device->message_ram[TX_EVENT_FIFO + index * 2U + 1U];
        unsigned kind = (attributes >> EVENT_TYPE_SHIFT) & 3U;
        if ((uint8_t)(attributes >> MARKER_SHIFT) != device->marker ||
            (kind != 1U && kind != 2U)) {
            return XLINK_CORRUPT;
        }
        can->TXEFA = index;
        can->IR = FDCAN_IR_TEFN | FDCAN_IR_TCF;
        *state = XLINK_STM32_CAN_SENT;
    } else if (!(can->TXBRP & mask) && !(can->TXBTO & mask) &&
               (can->IR & FDCAN_IR_TCF) && (can->TXBCF & mask)) {
        can->IR = FDCAN_IR_TCF;
        *state = device->cancelling ? XLINK_STM32_CAN_ABORTED
                                    : XLINK_STM32_CAN_FAILED;
    } else {
        /* A software read can observe request synchronization in progress. */
        *state = XLINK_STM32_CAN_PENDING;
        return XLINK_OK;
    }
    device->tx_mask = 0;
    device->cancelling = false;
    return XLINK_OK;
}

static xlink_status_t receive(void* context, uint8_t* storage,
                              xlink_transport_frame_t* frame) {
    xlink_example_can_t* device = context;
    FDCAN_GlobalTypeDef* can = device->registers;
    if (can->RXGFC & FDCAN_RXGFC_F0OM) {
        return XLINK_DENIED;
    }
    uint32_t fifo = can->RXF0S;
    if (fifo & FDCAN_RXF0S_RF0L) {
        can->IR = FDCAN_IR_RF0L;
        return XLINK_IO;
    }
    if (!(fifo & FDCAN_RXF0S_F0FL)) {
        return XLINK_NOT_FOUND;
    }
    unsigned index = (fifo & FDCAN_RXF0S_F0GI) >> FDCAN_RXF0S_F0GI_Pos;
    if (index >= FIFO_ELEMENTS) {
        return XLINK_CORRUPT;
    }
    const volatile uint32_t* box =
        device->message_ram + RX_FIFO0 + index * ELEMENT_WORDS;
    uint32_t id = box[0];
    uint32_t control = box[1];
    bool fd = ((control >> FD_SHIFT) & 1U) != 0U;
    unsigned dlc = (control >> DLC_SHIFT) & 15U;
    if (((id >> RTR_SHIFT) & 3U) != 2U || (!fd && dlc > 8U)) {
        can->RXF0A = index;
        return XLINK_CORRUPT;
    }
    uint8_t size = payload_size(dlc);
    for (unsigned offset = 0; offset < size; offset += 4U) {
        xlink_example_unpack(storage, size, offset, box[2U + offset / 4U]);
    }
    can->RXF0A = index;
    *frame = (xlink_transport_frame_t){
        .can_id = id & XLINK_CAN_EXTENDED_ID_MAX,
        .data = storage,
        .size = size,
        .flags = (uint8_t)(XLINK_TRANSPORT_EXTENDED |
                           (fd ? XLINK_TRANSPORT_FD : 0U))};
    return XLINK_OK;
}

static xlink_status_t fence(void* context) {
    xlink_example_can_t* device = context;
    FDCAN_GlobalTypeDef* can = device->registers;
    can->IE = 0;
    can->ILE = 0;
    xlink_status_t status = device->fence_irq(device->context);
    if (status != XLINK_OK) {
        return status;
    }
    uint32_t pending = can->TXBRP;
    if (pending) {
        device->cancelling = true;
        can->TXBCR = pending;
        return XLINK_BUSY;
    }
    can->CCCR |= FDCAN_CCCR_INIT;
    if (!(can->CCCR & FDCAN_CCCR_INIT)) {
        return XLINK_BUSY;
    }
    /* Request cancellation again if the peripheral latched a committed write
     * while switching to initialization. Clock gating belongs to the board. */
    if (can->TXBRP) {
        return XLINK_BUSY;
    }
    uint32_t fifo0 = can->RXF0S;
    if (fifo0 & FDCAN_RXF0S_F0FL) {
        can->RXF0A = (fifo0 & FDCAN_RXF0S_F0GI) >> FDCAN_RXF0S_F0GI_Pos;
        return XLINK_BUSY;
    }
    uint32_t fifo1 = can->RXF1S;
    if (fifo1 & FDCAN_RXF1S_F1FL) {
        can->RXF1A = (fifo1 & FDCAN_RXF1S_F1GI) >> FDCAN_RXF1S_F1GI_Pos;
        return XLINK_BUSY;
    }
    uint32_t event_fifo = can->TXEFS;
    if (event_fifo & FDCAN_TXEFS_EFFL) {
        can->TXEFA = (event_fifo & FDCAN_TXEFS_EFGI) >> FDCAN_TXEFS_EFGI_Pos;
        return XLINK_BUSY;
    }
    can->IR = FDCAN_IR_RF0L | FDCAN_IR_RF1L | FDCAN_IR_TC | FDCAN_IR_TCF |
              FDCAN_IR_TEFN | FDCAN_IR_TEFL;
    device->tx_mask = 0;
    device->cancelling = false;
    return XLINK_OK;
}

const xlink_stm32_can_ops_t xlink_example_can_ops = {
    .submit = submit, .inspect = inspect, .receive = receive, .fence = fence};
