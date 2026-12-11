/**
 * \file            fabric_evidence.c
 * \brief           Consume the installed Fabric evidence collector
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/fabric/evidence.h>

int main(void) {
    return xlink_fabric_evidence_init(NULL, NULL, NULL, 0, NULL) !=
           XLINK_INVALID;
}
