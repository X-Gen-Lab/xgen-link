/**
 * \file            fabric.c
 * \brief           Consume the installed Fabric record channel
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/fabric/ipc.h>

int main(void) {
    return xlink_fabric_ipc_init(NULL, NULL) != XLINK_INVALID;
}
