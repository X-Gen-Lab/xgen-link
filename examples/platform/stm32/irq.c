/**
 * \file            irq.c
 * \brief           Mask and fence STM32 NVIC wake sources without clearing
 * evidence \author          X-Gen Lab \version         4.0.0 \date 2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "device.h"

static bool external_line(IRQn_Type line) {
    uint32_t banks = (SCnSCB->ICTR & SCnSCB_ICTR_INTLINESNUM_Msk) + 1U;
    return (int32_t)line >= 0 && (uint32_t)line / 32U < banks;
}

void xlink_example_irq_wake(IRQn_Type line, void (*notify)(void*),
                            void* owner) {
    if (external_line(line)) {
        NVIC_DisableIRQ(line);
        if (notify) {
            notify(owner);
        }
    }
}

xlink_status_t xlink_example_irq_fence(void* context) {
    const xlink_example_irqs_t* irqs = context;
    if (__get_IPSR() != 0U || !irqs || (irqs->count && !irqs->lines)) {
        return XLINK_INVALID;
    }
    for (unsigned i = 0U; i < irqs->count; ++i) {
        if (!external_line(irqs->lines[i])) {
            return XLINK_INVALID;
        }
    }
    for (unsigned i = 0U; i < irqs->count; ++i) {
        NVIC_DisableIRQ(irqs->lines[i]);
        NVIC_ClearPendingIRQ(irqs->lines[i]);
    }
    for (unsigned i = 0U; i < irqs->count; ++i) {
        if (NVIC_GetActive(irqs->lines[i])) {
            return XLINK_BUSY;
        }
    }
    return XLINK_OK;
}
