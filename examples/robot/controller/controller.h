/**
 * \file            controller.h
 * \brief           One complete controller activation on the reference robot
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_ROBOT_CONTROLLER_H
#define XLINK_ROBOT_CONTROLLER_H

#include <xlink/codec/compact.h>

/** \brief Exercise the deployment with one Compact mailbox from the leaf.
 * Each call owns independent runtime storage and modeled microsecond clock.
 * Return a Canonical report for the adopted input only after the timed,
 * overload, retirement and revocation cases complete. Failure publishes no
 * report. Caller storage is disjoint and borrowed until return.
 */
xlink_status_t robot_controller_run(const uint8_t* input, size_t input_size,
                                    uint8_t* status, size_t capacity,
                                    size_t* written);

#endif /* XLINK_ROBOT_CONTROLLER_H */
