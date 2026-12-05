/**
 * \file            messaging_can.c
 * \brief           Compile and link the installed trusted CAN integration
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/can/messaging.h>

int main(void) {
    return xlink_messaging_can_send(NULL, NULL, 0) == XLINK_INVALID &&
                   xlink_messaging_can_accept(NULL, NULL) == XLINK_INVALID
               ? 0
               : 1;
}
