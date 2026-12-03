/**
 * \file            frame_internal.h
 * \brief           Shared static CAN lane allocation rule
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_FRAME_INTERNAL_H
#define XLINK_BINDINGS_CAN_FRAME_INTERNAL_H

#include <xlink/bindings/can/frame.h>

/* A Compact allocation owns its mapping key at every physical priority. */
static inline bool xlink_transport_allocation_conflicts(uint32_t a,
                                                        uint8_t a_mode,
                                                        uint32_t b,
                                                        uint8_t b_mode) {
    uint32_t difference = a ^ b;
    return !difference || ((a_mode == XLINK_TRANSPORT_COMPACT ||
                            b_mode == XLINK_TRANSPORT_COMPACT) &&
                           !(difference & UINT32_C(0x03ffffff)));
}

#endif /* XLINK_BINDINGS_CAN_FRAME_INTERNAL_H */
