/**
 * \file            snapshot_internal.h
 * \brief           Snapshot publication reserved by a local transaction
 * \author          X-Gen Lab
 */
#ifndef XLINK_MANAGEMENT_SNAPSHOT_INTERNAL_H
#define XLINK_MANAGEMENT_SNAPSHOT_INTERNAL_H

#include <xlink/management/snapshot.h>

xlink_status_t xlink_management_commit(
    xlink_management_t* state, const xlink_management_snapshot_t* candidate,
    const uint8_t* proof, size_t proof_size, uint64_t now_us,
    const xlink_management_snapshot_t** retired, const void* owner);

#endif /* XLINK_MANAGEMENT_SNAPSHOT_INTERNAL_H */
