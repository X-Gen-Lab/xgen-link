/**
 * \file            fabric_configuration_linux.c
 * \brief           Consume the installed Linux configuration journal
 * \author          X-Gen Lab
 */
#include <xlink/ports/linux/fabric_configuration.h>

int main(void) {
    return xlink_linux_configuration_journal_provision(NULL) != XLINK_INVALID;
}
