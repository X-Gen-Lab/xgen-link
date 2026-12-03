/**
 * \file            messaging.c
 * \brief           Compile and link an installed messaging consumer
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/messaging/delivery.h>
#include <xlink/messaging/stream.h>

int main(void) {
    xlink_messaging_identity_t identity = {0, 0, false, false};
    uint64_t msg = UINT64_MAX;
    uint64_t tx = UINT64_MAX;
    if (xlink_messaging_claim(&identity, &msg, &tx) != XLINK_OK || msg || tx) {
        return 1;
    }
    return xlink_delivery_init(NULL, NULL, 0) == XLINK_INVALID ? 0 : 1;
}
