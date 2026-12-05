/**
 * \file            record.h
 * \brief           Complete record and synchronous COPY handoff contract
 * \author          X-Gen Lab
 */
#ifndef XLINK_TRANSPORT_RECORD_H
#define XLINK_TRANSPORT_RECORD_H

#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Borrowed record bytes at the transport boundary.
 * Times are monotonic microseconds in the local owner's time domain.
 * first_us is the original local observation anchor and deadline_us is
 * exclusive. A binding keeps both values while retrying a staged record.
 * The view makes no assertion about the source's time domain or identity.
 */
typedef struct {
    const uint8_t* data;
    uint16_t size;
    uint64_t first_us;
    uint64_t deadline_us;
} xlink_record_t;

/** \brief Accept a single record. OK copies or completes all use of the data
 * before return. BUSY retains no data and leaves the offer available for
 * retry. Any other status rejects the record. The callback may not reenter
 * its binding. The pointer and the pointed-to data expire on return.
 */
typedef xlink_status_t (*xlink_record_accept_fn)(void* context,
                                                 const xlink_record_t* record);

/** \brief Admit a record for a synchronous copy. The caller retains its
 * buffer, including on BUSY. OK allows immediate reuse. Completion may
 * precede transmission, reception or application adoption.
 */
typedef xlink_status_t (*xlink_record_submit_fn)(void* context,
                                                 const xlink_record_t* record,
                                                 uint64_t now_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_TRANSPORT_RECORD_H */
