/**
 * \file            assurance.c
 * \brief           Compile and link an installed assurance consumer
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/assurance/admission.h>

int main(void) {
    return xlink_assurance_init(NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
