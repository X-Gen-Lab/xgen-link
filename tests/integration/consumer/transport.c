/**
 * \file            transport.c
 * \brief           Consume the medium-independent budgets from C11 or C++17
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/transport/budget.h>

int main(void) {
    const xlink_transport_demand_t job = {160, 10000, 5000, 1};
    const xlink_transport_bounds_t bounds = {160, 0, 1900, 1};
    const xlink_transport_interference_t higher = {160, 20000, 0, 1};
    xlink_transport_response_t proof;
    return xlink_transport_admit(&job, &bounds, &higher, 1, &proof) ==
                       XLINK_OK &&
                   proof.slack_us == 2620
               ? 0
               : 1;
}
