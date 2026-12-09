/**
 * \file            diagnostics.c
 * \brief           Consume the installed diagnostics component
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stddef.h>
#include <xlink/diagnostics/trace.h>

int main(void) {
    return xlink_trace_init(NULL, NULL, 0, NULL) == XLINK_INVALID ? 0 : 1;
}
