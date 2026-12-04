/**
 * \file            firmware.c
 * \brief           Consume two independently supplied records on an ATmega644P
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "config.h"
#include "config_input.h"
#include <stddef.h>

/* The host reads this target mailbox only after main returns successfully.
 * AVR's size_t following the 96 data bytes is a little-endian u16. */
_Static_assert(sizeof(size_t) == 2 &&
                   offsetof(robot_config_wire_t, size) == ROBOT_RECORD_CAPACITY,
               "unexpected MCU capture layout");
robot_config_wire_t robot_config_reply;

int main(void) {
    return robot_config_serve(&config_request, &config_retry,
                              &robot_config_reply)
               ? 0
               : 1;
}
