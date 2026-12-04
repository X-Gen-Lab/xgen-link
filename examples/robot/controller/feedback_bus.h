/**
 * \file            feedback_bus.h
 * \brief           Controller feedback on a shared, modeled CAN mailbox
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_ROBOT_FEEDBACK_BUS_H
#define XLINK_ROBOT_FEEDBACK_BUS_H

#include <stdbool.h>
#include <stdint.h>

/* Shared Classic CAN model used at both admission and frame handoff. */
enum { ROBOT_FRAME_US = 160, ROBOT_FEEDBACK_PERIOD_US = 20000 };

/** \brief Offer the four-byte velocity feedback at the next frame boundary
 * while an eight-byte segmented diagnostic transfer remains in progress. */
bool robot_feedback_cycle(uint32_t sequence, const uint8_t* payload);

#endif /* XLINK_ROBOT_FEEDBACK_BUS_H */
