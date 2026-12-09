/**
 * \file            ipc.h
 * \brief           Bounded process-shared single-producer record queue
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_PORTS_LINUX_IPC_H
#define XLINK_PORTS_LINUX_IPC_H

#include <stdbool.h>
#include <stddef.h>
#include <xlink/transport/record.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Exactly one writer and one reader own each mapped direction. */
typedef enum {
    XLINK_LINUX_IPC_PRODUCER = 1,
    XLINK_LINUX_IPC_CONSUMER = 2
} xlink_linux_ipc_role_t;

/** \brief A product-managed POSIX name and fresh nonzero generation.
 * Both endpoints use an identical native ABI, geometry and CLOCK_MONOTONIC
 * domain. The name grants access to the trusted deployment's processes under
 * its user ID. Use a second direction for bidirectional records.
 */
typedef struct {
    const char* name;
    uint64_t generation;
    uint16_t slot_count;
    uint16_t max_record;
} xlink_linux_ipc_config_t;

/** \brief Caller-owned local handle. Zero before first use. Each handle has
 * one owner. Fields are private. A forked child uses its own attachment.
 */
typedef struct {
    void* mapping;
    size_t bytes;
    size_t stride;
    uint64_t now_us;
    uint16_t slots;
    uint16_t max_record;
    int descriptor;
    xlink_linux_ipc_role_t role;
    bool calling;
} xlink_linux_ipc_t;

/** \brief Exact mapped bytes on this Linux ABI. Slot count must be a power of
 * two to preserve indexing across counter wrap. Errors preserve bytes.
 */
xlink_status_t xlink_linux_ipc_bytes(uint16_t slots, uint16_t max_record,
                                     size_t* bytes);

/** \brief Create and reserve a fresh mode-0600 POSIX object and attach the
 * named role.
 * Existing queue names return BUSY. The fd locks enforce one producer and
 * consumer. The owner coordinates peer launch and any wake descriptor.
 */
xlink_status_t xlink_linux_ipc_create(xlink_linux_ipc_t* ipc,
                                      const xlink_linux_ipc_config_t* config,
                                      xlink_linux_ipc_role_t role);

/** \brief Attach and verify format, extent, generation and geometry. An
 * occupied role or an incomplete creation gives BUSY. Geometry disagreement
 * or an expired generation rejects the attachment without changing it.
 */
xlink_status_t xlink_linux_ipc_attach(xlink_linux_ipc_t* ipc,
                                      const xlink_linux_ipc_config_t* config,
                                      xlink_linux_ipc_role_t role);

/** \brief Copy one record into a free slot and release-publish it.
 * Compatible with xlink_record_submit_fn. Neither queue pressure nor a
 * successful submission changes the caller's original timestamps.
 */
xlink_status_t xlink_linux_ipc_submit(void* context,
                                      const xlink_record_t* record,
                                      uint64_t now_us);

/** \brief Offer one slot. BUSY keeps a valid record at the queue head until
 * retry or expiry. The callback may only borrow bytes through return. A
 * producer publishes no new contents to that slot before it is released.
 */
xlink_status_t xlink_linux_ipc_rx_step(xlink_linux_ipc_t* ipc, uint64_t now_us,
                                       xlink_record_accept_fn accept,
                                       void* context);

/** \brief Release one process attachment after its owner is fenced.
 * The queue and outstanding records remain for the same generation.
 */
xlink_status_t xlink_linux_ipc_close(xlink_linux_ipc_t* ipc);

/** \brief Retire the exact named generation only when both roles are closed.
 * No old attachment can cross into a replacement queue. Use a fresh
 * generation when creating it. Opening or closing never resets counters.
 */
xlink_status_t xlink_linux_ipc_unlink(const xlink_linux_ipc_config_t* config);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_LINUX_IPC_H */
