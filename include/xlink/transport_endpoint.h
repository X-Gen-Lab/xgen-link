/**
 * \file            transport_endpoint.h
 * \brief           Static network representations for kernel Flows
 * \author          X-Gen Lab
 */
#ifndef XLINK_TRANSPORT_ENDPOINT_H
#define XLINK_TRANSPORT_ENDPOINT_H

#include <xlink/kernel.h>
#include <xlink/transport_rx.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Schema carried by the fixed eight-byte Compact SAMPLE. */
#define XLINK_TRANSPORT_VELOCITY_I16_SCHEMA 1U

/** \brief Audited T2 bounds, in microseconds. age_at_first_us covers source
 * acquisition through the receiver's first frame admission, including queues.
 * RX and kernel share one monotonic clock. Zero age requires a proven bound.
 * Reassembly, retries and application wait spend the remaining lifespan. */
typedef struct {
    uint32_t lifespan_us;
    uint32_t age_at_first_us;
} xlink_transport_freshness_t;

/** \brief One immutable admission. The lane is the exact registered RX
 * descriptor, or the corresponding static geometry for a transmit-only Flow.
 * Its extended identifier includes the physical arbitration priority.
 * Generation pins this link mapping; both node generations are pinned too. */
typedef struct {
    const xlink_transport_rx_lane_t* lane;
    const xlink_transport_freshness_t* freshness;
    uint64_t generation;
    uint64_t source_generation;
    uint64_t target_generation;
    uint32_t flow_id;
    uint8_t requirements;
} xlink_transport_map_t;

/** \brief Borrowed manifest on one interface. Init and all operations are
 * serialized. Fence any old TX/RX callbacks before replacing the manifest. */
typedef struct {
    xlink_kernel_t* kernel;
    const xlink_transport_map_t* maps;
    uint16_t interface_id;
    uint8_t count;
} xlink_transport_endpoint_t;

/** \brief Validate all mappings before publishing the port. The kernel and
 * both node references must already be active. Manifest storage remains valid
 * through the last callback. Mapping replacement requires bilateral drain. */
xlink_status_t xlink_transport_endpoint_init(xlink_transport_endpoint_t* port,
                                             xlink_kernel_t* kernel,
                                             uint16_t interface_id,
                                             const xlink_transport_map_t* maps,
                                             uint8_t count);

/** \brief Encode one local-to-peer Flow into disjoint caller storage. The
 * result is a full Canonical hop envelope or eight Compact data bytes.
 * Compact is single-hop and requires remaining_hops zero. On failure neither
 * output changes. A successful copy is eligible for a matching TX generation.
 */
xlink_status_t xlink_transport_endpoint_encode(
    const xlink_transport_endpoint_t* port, uint32_t can_id,
    uint64_t generation, const xlink_kernel_message_t* message,
    uint8_t remaining_hops, uint64_t now_us, uint8_t* out, size_t capacity,
    uint16_t* written);

/** \brief RX accept callback. Validate both Canonical checksums or restore a
 * trusted Compact sample, then copy into the local destination's kernel slot.
 * Only a later kernel step delivers it. Repeated BUSY preserves the deadline.
 */
xlink_status_t
xlink_transport_endpoint_accept(void* context,
                                const xlink_transport_rx_record_t* record);

/** \brief Compact-only RX callback for statically linked constrained leaves.
 * Uses the same mapping, generation, freshness and kernel admission rules. */
xlink_status_t
xlink_transport_compact_accept(void* context,
                               const xlink_transport_rx_record_t* record);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_TRANSPORT_ENDPOINT_H */
