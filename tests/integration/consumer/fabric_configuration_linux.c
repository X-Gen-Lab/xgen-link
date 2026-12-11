/**
 * \file            fabric_configuration_linux.c
 * \brief           Consume the installed Linux configuration journal
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/fabric_configuration.h>

int main(void) {
    return xlink_linux_configuration_journal_provision(NULL) != XLINK_INVALID;
}
