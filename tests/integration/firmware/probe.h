/**
 * \file            probe.h
 * \brief           Semihosted result for the Cortex-M0 workload images
 * \author          X-Gen Lab
 */
#ifndef XLINK_TEST_FIRMWARE_PROBE_H
#define XLINK_TEST_FIRMWARE_PROBE_H

#include <stdbool.h>
#include <stddef.h>

extern void xlink_console_put(char ch);

static int probe_result(bool passed, size_t runtime_bytes) {
    const char* prefix = "runtime=";
    while (*prefix) {
        xlink_console_put(*prefix++);
    }
    char digits[3 * sizeof(size_t)];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + runtime_bytes % 10U);
        runtime_bytes /= 10U;
    } while (runtime_bytes);
    while (count) {
        xlink_console_put(digits[--count]);
    }
    const char* result = passed ? " XLINK PASS\n" : " XLINK FAIL\n";
    while (*result) {
        xlink_console_put(*result++);
    }
    return passed ? 0 : 1;
}

#endif /* XLINK_TEST_FIRMWARE_PROBE_H */
