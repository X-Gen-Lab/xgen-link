/**
 * \file            fabric_schema.c
 * \brief           Verify generated fixed-width and numeric schema contracts
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_schema.h"

#include <string.h>

_Static_assert(XLINK_SCHEMA_SETTING_ID == XLINK_SCHEMA_SETTING_V2_ID,
               "stable Schema identity");
_Static_assert(XLINK_SCHEMA_SETTING_VERSION == 1U &&
                   XLINK_SCHEMA_SETTING_V2_VERSION == 2U,
               "distinct Schema versions");
_Static_assert(XLINK_SCHEMA_SETTING_LIMIT_SCALE_NUMERATOR == 1U &&
                   XLINK_SCHEMA_SETTING_LIMIT_SCALE_DENOMINATOR == 4U,
               "canonical rational scale");

int main(void) {
    xlink_schema_setting_t current = {.limit = 400};
    xlink_schema_setting_v2_t upgraded = {.limit = 3000};
    uint8_t payload[] = {0x81U, 0x81U};
    const uint8_t setting_expected[] = {0x90U, 0x01U};
    if (xlink_schema_setting_encode(payload, sizeof(payload), &current) !=
            XLINK_OK ||
        memcmp(payload, setting_expected, sizeof(payload)) != 0 ||
        xlink_schema_setting_v2_decode(payload, sizeof(payload), &upgraded) !=
            XLINK_OK ||
        upgraded.limit != current.limit) {
        return 1;
    }
    current.limit = 1025U;
    if (xlink_schema_setting_encode(payload, sizeof(payload), &current) !=
            XLINK_INVALID ||
        memcmp(payload, setting_expected, sizeof(payload)) != 0) {
        return 2;
    }
    xlink_schema_limits_t before = {.exact = INT64_MIN, .pair = {5U, 10U}};
    uint8_t values[XLINK_SCHEMA_LIMITS_BYTES];
    if (xlink_schema_limits_encode(values, sizeof(values), &before) !=
        XLINK_OK) {
        return 3;
    }
    xlink_schema_limits_t after = {.exact = INT64_MAX, .pair = {71U, 72U}};
    values[10] = 4U;
    if (xlink_schema_limits_decode(values, sizeof(values), &after) !=
            XLINK_CORRUPT ||
        after.exact != INT64_MAX || after.pair[0] != 71U ||
        after.pair[1] != 72U) {
        return 4;
    }
    values[10] = 10U;
    if (xlink_schema_limits_decode(values, sizeof(values), &after) !=
            XLINK_OK ||
        after.exact != INT64_MIN || after.pair[0] != 5U ||
        after.pair[1] != 10U) {
        return 5;
    }
    memset(values, 0xA5, sizeof(values));
    before.pair[1] = 11U;
    if (xlink_schema_limits_encode(values, sizeof(values), &before) !=
            XLINK_INVALID ||
        values[0] != 0xA5U || values[11] != 0xA5U) {
        return 6;
    }
    return 0;
}
