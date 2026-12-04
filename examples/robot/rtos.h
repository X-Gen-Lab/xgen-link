/**
 * \file            rtos.h
 * \brief           Value-copied mailbox inputs for the reference RTOS owner
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_ROBOT_RTOS_H
#define XLINK_ROBOT_RTOS_H

#include <stdint.h>

#ifdef XLINK_DEMO_ROBOT
#include <stdbool.h>
#include <xlink/codec/compact.h>

enum { ROBOT_RTOS_INPUTS = 3 };

typedef uint8_t robot_rtos_event_t[XLINK_COMPACT_RECORD_SIZE];

/** Run the controller in the caller's owner task with the dequeued input and
 * verify its emitted status. The controller supplies its modeled T2 clock. */
bool robot_rtos_controller(const uint8_t input[XLINK_COMPACT_RECORD_SIZE]);
#else
enum { ROBOT_RTOS_INPUTS = 2 };

typedef uint8_t robot_rtos_event_t[1];
#endif

/** The first two entries wake the local node pair. The optional third entry
 * is a complete driver mailbox copied by the platform queue. */
extern const robot_rtos_event_t robot_rtos_inputs[ROBOT_RTOS_INPUTS];

#endif /* XLINK_ROBOT_RTOS_H */
