/**
 * \file            system_runtime.c
 * \brief           Consume the installed system runtime component
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/runtime/records.h>

int main(void) {
    return xlink_runtime_record_accept(NULL, NULL) == XLINK_INVALID ? 0 : 1;
}
