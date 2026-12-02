/**
 * \file            shared_memory.h
 * \brief           Shared-memory SPSC packet binding
 * \author          X-Gen Lab
 */
#ifndef XLINK_SHARED_MEMORY_H
#define XLINK_SHARED_MEMORY_H

#include <xlink/config.h>
#if XLINK_HAS_SHARED_MEMORY
#include <xlink/bindings.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Exactly one producer and one consumer attach to each ring.
 */
typedef enum { XLINK_SHM_PRODUCER, XLINK_SHM_CONSUMER } xlink_shm_role_t;

/**
 * \brief           Process-local view of a separately owned shared region
 * \details         Create stable local views with xlink_shm_attach. Each view
 *                  is serialized by its owner. Never copy this view into the
 *                  mapped bytes. Use a separate ring for the reverse path.
 */
typedef struct {
    void* region;
    size_t stride;
    uint32_t slots;
    uint32_t mtu;
    uint32_t neighbor;
    xlink_shm_role_t role;
    bool receiving;
} xlink_shm_t;

/**
 * \brief           Measure shared bytes and alignment for exactly slots packets
 * \details         MTU is the maximum encoded network packet size in bytes.
 *                  Both outputs are set on success. No heap or OS calls.
 */
xlink_status_t xlink_shm_requirements(uint32_t slots, uint32_t mtu,
                                      size_t* bytes, size_t* alignment);

/**
 * \brief           Initialize a private, unpublished or quiescent shared region
 * \details         Publish the format with an external startup barrier.
 *                  Quiesce both owners before reformatting or unmapping.
 */
xlink_status_t xlink_shm_format(void* region, size_t bytes, uint32_t slots,
                                uint32_t mtu);

/**
 * \brief           Attach a local mapping and the opposite link station
 * \details         Peers need the same byte order and shared atomic ABI.
 *                  Atomics must be coherent and address-free across mappings.
 *                  A failed attach leaves the output unchanged.
 */
xlink_status_t xlink_shm_attach(xlink_shm_t* port, void* region, size_t bytes,
                                uint32_t neighbor, xlink_shm_role_t role);

/**
 * \brief           Runtime TX callback for the producer direction
 * \details         Publish after copying the complete packet. BUSY admits no
 *                  bytes. FIFO ordering applies to every priority. The caller
 *                  owns any wakeup used to notify the consumer after success.
 */
xlink_status_t xlink_shm_send(void* port, uint32_t next_hop,
                              const uint8_t* packet, size_t size,
                              uint8_t priority);

/**
 * \brief           Offer up to budget packets from the consumer direction
 * \details         The callback borrows bytes only until return. BUSY keeps the
 *                  oldest record. Success or a hard rejection releases that
 *                  slot. A hard rejection is reported immediately. Retired
 *                  counts releases during this call, including rejected slots.
 */
xlink_status_t xlink_shm_receive(xlink_shm_t* port, size_t budget,
                                 xlink_link_receive_fn receive, void* context,
                                 size_t* retired);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_HAS_SHARED_MEMORY */
#endif /* XLINK_SHARED_MEMORY_H */
