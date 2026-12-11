/**
 * \file            pool.h
 * \brief           Platform-fenced shared buffer ownership
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_FABRIC_POOL_H
#define XLINK_FABRIC_POOL_H

#include <xlink/fabric/ipc.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Borrow leaves ownership with the producer while transfer moves
 * ownership to the target. Neither permits further source access while the
 * offer or target access is outstanding.
 */
typedef enum {
    XLINK_FABRIC_BORROW = 1,
    XLINK_FABRIC_TRANSFER
} xlink_fabric_pool_mode_t;

typedef struct xlink_fabric_pool xlink_fabric_pool_t;

/** \brief Scope and one issue of one buffer slot in an active pool. Copy
 * the whole value when sending it through a synchronized local control
 * channel. The native ticket is only meaningful in the pool's address space.
 */
typedef struct {
    const xlink_fabric_pool_t* pool;
    uint64_t generation;
    uint64_t issue;
    xlink_fabric_domain_identity_t source;
    xlink_fabric_domain_identity_t target;
    uint16_t index;
} xlink_fabric_pool_lease_t;

/** \brief Obtain last-access evidence for the exact loan. A successful
 * provider result proves no remaining CPU, IRQ or DMA access to the offer
 * and makes its final writes visible. Other results retain the live lease.
 * The callback runs outside the guard and is idempotent for a lease.
 * It must not reenter the deployment owner's pool operations.
 */
typedef xlink_status_t (*xlink_fabric_pool_last_access_fn)(
    void* context, const xlink_fabric_pool_lease_t* loan,
    xlink_fabric_pool_mode_t mode);

/** \brief Caller-owned slot metadata. Fields are private. */
typedef struct {
    uint64_t issue;
    uint16_t size;
    uint8_t state;
    xlink_fabric_pool_mode_t mode;
} xlink_fabric_pool_slot_t;

/** \brief Static coherent buffer region, synchronized between the named
 * domains. Metadata, blocks and provider state are disjoint. The product
 * provides the correct alignment and visibility for any platform DMA.
 */
typedef struct {
    xlink_fabric_domain_identity_t source;
    xlink_fabric_domain_identity_t target;
    xlink_fabric_sync_t sync;
    xlink_fabric_pool_slot_t* slots;
    uint8_t* payload;
    size_t payload_bytes;
    uint64_t generation;
    xlink_fabric_pool_last_access_fn last_access;
    void* context;
    uint16_t capacity;
    uint16_t block_size;
} xlink_fabric_pool_config_t;

/** \brief Zero before first use. Keep the generation watermark. The
 * deployment owner serializes init, reclaim, quiesce and retire. Producer
 * and consumer calls are serialized against these through the guard.
 */
struct xlink_fabric_pool {
    const xlink_fabric_pool_config_t* config;
    xlink_fabric_sync_t sync;
    uint64_t generation;
    uint16_t in_use;
    bool accepting;
};

/** \brief Target view during one live loan. writable is set only for a
 * transferred owner. Stop all access before the provider confirms reclaim.
 * This view only allocates storage; the message's own deadline still applies.
 */
typedef struct {
    const uint8_t* data;
    uint8_t* writable;
    uint16_t size;
} xlink_fabric_pool_view_t;

/** \brief Initialize after fencing both owners and any previous activation. */
xlink_status_t xlink_fabric_pool_init(xlink_fabric_pool_t* pool,
                                      const xlink_fabric_pool_config_t* config);

/** \brief Reserve one block for the source. On OK data has block_size
 * writable bytes. The source holds the storage until offer or cancel.
 * BUSY reports current depletion. EXHAUSTED requires a new generation.
 */
xlink_status_t xlink_fabric_pool_reserve(xlink_fabric_pool_t* pool,
                                         uint64_t generation,
                                         xlink_fabric_pool_lease_t* lease,
                                         uint8_t** data);

/** \brief Publish initialized bytes in a reservation and consume its lease
 * on OK. Hand the produced loan to the target using a synchronized,
 * generation-bound channel. Negative returns retain the original lease.
 */
xlink_status_t
xlink_fabric_pool_offer(xlink_fabric_pool_t* pool,
                        const xlink_fabric_pool_lease_t* reservation,
                        xlink_fabric_pool_mode_t mode, uint16_t size,
                        xlink_fabric_pool_lease_t* loan);

/** \brief Take a live offer once in the declared target owner. An old,
 * cancelled or duplicate issue does not return any data pointer.
 */
xlink_status_t xlink_fabric_pool_take(xlink_fabric_pool_t* pool,
                                      const xlink_fabric_pool_lease_t* loan,
                                      xlink_fabric_pool_view_t* view);

/** \brief Return an unshared reservation after the source's final access. */
xlink_status_t
xlink_fabric_pool_cancel(xlink_fabric_pool_t* pool,
                         const xlink_fabric_pool_lease_t* reservation);

/** \brief Fence an offered or held loan by its exact issue. A successful
 * borrow returns a fresh reservation to the original owner via returned.
 * A transfer releases the block to the pool and leaves returned untouched.
 * After a failed proof the loan stays reserved, with no new target access.
 */
xlink_status_t xlink_fabric_pool_reclaim(xlink_fabric_pool_t* pool,
                                         const xlink_fabric_pool_lease_t* loan,
                                         xlink_fabric_pool_lease_t* returned);

/** \brief Reject new reservations and offers while owned blocks settle. */
xlink_status_t xlink_fabric_pool_quiesce(xlink_fabric_pool_t* pool,
                                         uint64_t generation);

/** \brief Return pool storage only after all leases are returned and a
 * positive provider fence covers the full pool activation. A contended
 * guard or pending barrier allows retry with the same generation.
 */
xlink_status_t xlink_fabric_pool_retire(xlink_fabric_pool_t* pool,
                                        uint64_t generation,
                                        xlink_fabric_ipc_fence_fn fence,
                                        void* context);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_FABRIC_POOL_H */
