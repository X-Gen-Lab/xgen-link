/**
 * \file            layout.h
 * \brief           Private admission and return boundary for the M1 layout
 * trial \author          X-Gen Lab \copyright       Copyright (c) 2026 X-Gen
 * Lab
 */
#ifndef XLINK_M1_LAYOUT_H
#define XLINK_M1_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

#if M1_NODES != 1 && M1_NODES != 2
#error "The controlled comparisons use one or two nodes"
#endif
#if !defined(M1_POOL) || (M1_POOL != 0 && M1_POOL != 1)
#error "Select the dedicated or pooled layout explicitly"
#endif

typedef struct {
    uint32_t sequence;
    int16_t linear_mm_s;
    int16_t angular_mrad_s;
} m1_sample_t;

enum { M1_FULL = 254, M1_REJECTED = 255 };

/* One executor copies admitted samples. Rejection preserves the flow cursor.
 * A returned slot index is private to this executor and sequence lifetime. */
uint8_t m1_admit(uint8_t node, const m1_sample_t* sample);
bool m1_return(uint8_t node, uint8_t slot, const m1_sample_t* expected);

#endif
