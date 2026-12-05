/**
 * \file            record_internal.h
 * \brief           Common bounds for complete-record bindings
 * \author          X-Gen Lab
 */
#ifndef XLINK_TRANSPORT_RECORD_INTERNAL_H
#define XLINK_TRANSPORT_RECORD_INTERNAL_H

#include <xlink/transport/record.h>

static inline xlink_status_t xlink_record_check(const xlink_record_t* record,
                                                uint16_t max_record,
                                                uint64_t now_us) {
    if (!record || !record->data || !record->size ||
        record->first_us > now_us || record->deadline_us <= record->first_us) {
        return XLINK_INVALID;
    }
    if (now_us >= record->deadline_us) {
        return XLINK_TIMEOUT;
    }
    return record->size <= max_record ? XLINK_OK : XLINK_NO_SPACE;
}

static inline uint64_t xlink_record_deadline(uint64_t first_us,
                                             uint32_t lifetime_us) {
    return first_us <= UINT64_MAX - lifetime_us ? first_us + lifetime_us
                                                : UINT64_MAX;
}

#endif /* XLINK_TRANSPORT_RECORD_INTERNAL_H */
