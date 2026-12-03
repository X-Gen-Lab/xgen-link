/**
 * \file            topology.h
 * \brief           Bounded authenticated link-state management and route
 * publication \author          X-Gen Lab
 */
#ifndef XLINK_TOPOLOGY_H
#define XLINK_TOPOLOGY_H

#include "xlink/config.h"
#include "xlink/runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#if XLINK_HAS_TOPOLOGY

/** \brief           Unicast event port for a complete adjacency snapshot. */
#define XLINK_PORT_TOPOLOGY 0x0007U

/** \brief           Opaque graph owned by one serialized management executor.
 */
typedef struct xlink_topology xlink_topology_t;

/** \brief           Approved origin identity and its provisioned, nonzero
 * session. */
typedef struct {
    uint16_t node;
    uint32_t session;
} xlink_topology_origin_t;

/** \brief           One directed logical edge with positive additive cost. */
typedef struct {
    uint16_t node;
    uint16_t cost;
} xlink_adjacency_t;

/** \brief           Locally owned physical binding to an adjacent routing node.
 */
typedef struct {
    uint16_t neighbor;
    uint16_t cost;
    uint8_t interface_id;
    uint32_t next_hop;
} xlink_topology_link_t;

/**
 * \brief           Immutable graph membership and capacity bounds
 * \details         Origins are sorted by ascending node ID. The local origin
 *                  is included. Local links start up and refer to known peers.
 *                  A remote row may advertise at most max_neighbors edges.
 *                  max_lease_ms is in [1, 2^31). Lists are borrowed by init.
 */
typedef struct {
    uint16_t local;
    const xlink_topology_origin_t* origins;
    size_t origin_count;
    const xlink_topology_link_t* links;
    size_t link_count;
    uint8_t max_neighbors;
    uint32_t max_lease_ms;
} xlink_topology_config_t;

/**
 * \brief           Measure the target ABI's exact graph storage requirement
 * \param[in]       config: Deployment and explicit graph bounds.
 * \param[out]      bytes: Complete writable workspace size.
 * \param[out]      alignment: Workspace alignment in bytes.
 * \return          OK, INVALID or NO_SPACE. Errors preserve both outputs.
 */
xlink_status_t
xlink_topology_requirements(const xlink_topology_config_t* config,
                            size_t* bytes, size_t* alignment);

/**
 * \brief           Initialize a graph in aligned, exclusive caller storage
 * \param[in]       config: Immutable deployment; lists remain address-stable.
 * \param[in,out]   storage: Exclusive, disjoint workspace.
 * \param[in]       bytes: Workspace capacity in bytes.
 * \param[out]      topology: Graph handle on success, unmodified on rejection.
 * \return          OK, INVALID or NO_SPACE. Quiesce callbacks before freeing
 * storage.
 */
xlink_status_t xlink_topology_init(const xlink_topology_config_t* config,
                                   void* storage, size_t bytes,
                                   xlink_topology_t** topology);

/**
 * \brief           Encode a complete management event payload
 * \param[in]       revision: Strictly increasing, nonzero per origin session.
 * \param[in]       lease_ms: Lifetime below 2^31 ms, or zero for withdrawal.
 * \param[in]       neighbors: Complete list, NULL allowed when count is zero.
 * \param[in]       count: Number of neighbors, at most 255.
 * \param[out]      output: Disjoint writable byte span.
 * \param[in]       capacity: Available output bytes.
 * \param[out]      written: Encoded payload bytes on success.
 * \return          OK, INVALID or NO_SPACE. Errors preserve all outputs.
 */
xlink_status_t xlink_topology_encode(uint32_t revision, uint32_t lease_ms,
                                     const xlink_adjacency_t* neighbors,
                                     size_t count, uint8_t* output,
                                     size_t capacity, size_t* written);

/**
 * \brief           Replace one origin's authenticated adjacency snapshot
 * \details         Install as a local receive callback after runtime AEAD and
 *                  ACL admission. It copies the complete accepted row. Rejected
 *                  input preserves the graph and its revision watermark.
 * \param[in,out]   context: Graph handle.
 * \param[in]       message: Verified local unicast event and borrowed payload.
 * \param[in]       now_ms: Owner's monotonic millisecond clock.
 * \return          OK, DENIED, INVALID, NO_SPACE, UNSUPPORTED or DUPLICATE.
 */
xlink_status_t xlink_topology_observe(void* context, const xlink_msg_t* message,
                                      uint32_t now_ms);

/**
 * \brief           Record a local observation and mark routes for recomputation
 * \param[in,out]   topology: Serialized graph owner.
 * \param[in]       index: Local link position in the immutable configuration.
 * \param[in]       up: Whether the specified neighbor is reachable on this
 * link. \return          OK or INVALID. This call performs no I/O.
 */
xlink_status_t xlink_topology_set_link(xlink_topology_t* topology, size_t index,
                                       bool up);

/**
 * \brief           Compute and atomically publish primary and loop-free
 * alternates \details         Call outside runtime callbacks. This manager
 * exclusively owns the runtime's learned table. Static routes remain separately
 *                  configured. At most two table entries are needed per remote
 *                  origin. Failure preserves the installed learned table.
 * \param[in,out]   topology: Graph and temporary computation storage.
 * \param[in,out]   runtime: Runtime whose interfaces match local bindings.
 * \param[in]       now_ms: Same monotonic clock as observe, modulo 2^32.
 * \return          OK, BUSY, INVALID, NO_SPACE or UNSUPPORTED.
 */
xlink_status_t xlink_topology_apply(xlink_topology_t* topology,
                                    xlink_runtime_t* runtime, uint32_t now_ms);

/**
 * \brief           Query the next recomputation time without changing graph
 * state \param[in]       topology: Serialized graph owner. \param[in] now_ms:
 * Current monotonic milliseconds. \param[out]      delay_ms: Relative delay;
 * zero for dirty or due graphs. \return          True when a deadline was
 * written.
 */
bool xlink_topology_deadline(const xlink_topology_t* topology, uint32_t now_ms,
                             uint32_t* delay_ms);

#endif /* XLINK_HAS_TOPOLOGY */
#ifdef __cplusplus
}
#endif
#endif /* XLINK_TOPOLOGY_H */
