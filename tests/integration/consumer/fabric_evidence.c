/**
 * \file            fabric_evidence.c
 * \brief           Consume the installed Fabric evidence collector
 * \author          X-Gen Lab
 */
#include <xlink/fabric/evidence.h>

int main(void) {
    return xlink_fabric_evidence_init(NULL, NULL, NULL, 0, NULL) !=
           XLINK_INVALID;
}
