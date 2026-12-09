/**
 * \file            records.h
 * \brief           Canonical record ports for the single-owner application
 * runtime \author          X-Gen Lab \version         4.0.0 \date 2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_RUNTIME_RECORDS_H
#define XLINK_RUNTIME_RECORDS_H

#include <xlink/transport/record.h>
#include <xlink/xlink.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Canonical COPY to an explicitly selected link. The scratch, input
 * and provider storage are disjoint. The provider retains an independent copy
 * on success. All times use the local owner's monotonic microsecond clock.
 */
typedef struct {
    xlink_kernel_clock_fn now;
    void* clock_context;
    xlink_record_submit_fn submit;
    void* context;
    uint8_t* scratch;
    uint32_t residence_us;
    uint16_t capacity;
    bool calling; /**< Private. Initialize to false. */
} xlink_runtime_record_tx_t;

/** \brief Adapt a Runtime or Messaging send to a synchronous record COPY.
 * The link residence can tighten the original deadline. BUSY consumes no
 * record. The caller retains every byte on all returns.
 */
xlink_status_t xlink_runtime_record_send(void* context,
                                         const xlink_canonical_record_t* record,
                                         uint64_t deadline_us);

/** \brief Verify the endpoint's provisioned source and protection, and supply
 * an exclusive source expiry on the owner's clock for a timed SAMPLE. Leave
 * sample_expires_us at zero for untimed records. The receive anchor alone
 * cannot establish the sample's source expiry. All input expires on return.
 */
typedef xlink_status_t (*xlink_runtime_record_authorize_fn)(
    void* context, const xlink_canonical_record_t* record, uint64_t observed_us,
    uint64_t now_us, uint64_t* sample_expires_us);

/** \brief Ingress on a provisioned Canonical link with an explicit
 * authorization contract. The clock and runtime use the same time domain.
 * Protected envelopes use the Security and Assurance owners before application
 * ingress.
 */
typedef struct {
    xlink_t* runtime;
    xlink_kernel_clock_fn now;
    void* clock_context;
    xlink_runtime_record_authorize_fn authorize;
    void* context;
    bool calling; /**< Private. Initialize to false. */
} xlink_runtime_record_rx_t;

/** \brief Validate bytes, check the provisioned path, then offer to the owner.
 * The original receive anchor is retained across BUSY. A timed SAMPLE also
 * expires at the local path deadline. This function borrows the record only
 * until return and does not authorize on CRC alone.
 */
xlink_status_t xlink_runtime_record_accept(void* context,
                                           const xlink_record_t* record);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_RUNTIME_RECORDS_H */
