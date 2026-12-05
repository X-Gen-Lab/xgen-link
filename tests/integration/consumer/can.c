/**
 * \file            can.c
 * \brief           Consume CAN transport from standalone C or C++
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>

int main(void) {
    return xlink_transport_rx_init(NULL, NULL) == XLINK_INVALID &&
                   xlink_transport_tx_init(NULL, NULL) == XLINK_INVALID
               ? 0
               : 1;
}
