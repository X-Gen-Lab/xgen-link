/**
 * \file            runtime.h
 * \brief           Bounded multi-node runtime, routing and interface ownership
 * \author          X-Gen Lab
 */
#ifndef XLINK_RUNTIME_H
#define XLINK_RUNTIME_H

#include <xlink/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           One caller-serialized runtime in supplied aligned storage.
 */
typedef struct xlink_runtime xlink_runtime_t;

/** \brief           Reserved ingress identifier for messages from a local node.
 */
#define XLINK_LOCAL_INTERFACE 255U

/** \brief           Receive a synchronously borrowed, accepted message. */
typedef xlink_status_t (*xlink_receive_fn)(void* context,
                                           const xlink_msg_t* message,
                                           uint32_t now_ms);

/** \brief           Consume/copy one whole packet before returning OK. BUSY
 *                   consumes no bytes. The driver owns all later DMA access. */
typedef xlink_status_t (*xlink_transmit_fn)(void* context, uint32_t next_hop,
                                            const uint8_t* packet, size_t size,
                                            uint8_t priority);

/** \brief           Synchronously seal or open one packet. Output is borrowed
 *                   until the next operation on the same provider. */
typedef xlink_status_t (*xlink_transform_fn)(void* context,
                                             const xlink_msg_t* input,
                                             xlink_msg_t* output);

/** \brief           Endpoint admission after authentication. Ingress is the
 *                   actual interface or XLINK_LOCAL_INTERFACE for local work.
 */
typedef bool (*xlink_authorize_fn)(void* context, uint8_t ingress,
                                   uint32_t previous_hop,
                                   const xlink_msg_t* message);

/**
 * \brief           Optional per-node or per-interface traffic counters
 * \details         Caller initializes and owns these saturating counters. Read
 *                  under the runtime owner's serialization. Byte counts
 * describe complete network packets, including logical local transfers.
 */
typedef struct {
    uint32_t tx_packets;
    uint32_t tx_bytes;
    uint32_t rx_packets;
    uint32_t rx_bytes;
} xlink_traffic_stats_t;

/** \brief           Immutable node binding. All borrowed pointers stay valid
 *                   until node removal or runtime destruction. */
typedef struct {
    uint16_t id;         /**< Unicast address, 1 through 0x7fff. */
    uint32_t session;    /**< Nonzero incarnation selected by product. */
    uint32_t max_packet; /**< Encoded packet limit in bytes, zero inherits
                            runtime. */
    uint16_t max_queued; /**< Ordinary local queue limit. Feedback uses its own
                            reserve. */
    const uint16_t*
        groups; /**< Optional sorted or unsorted multicast membership. */
    size_t group_count; /**< Number of group IDs. Broadcast is implicit. */
    xlink_receive_fn
        receive;   /**< BUSY retries unicast, group delivery is best effort. */
    void* context; /**< Receive and authorize callback context. */
    xlink_authorize_fn authorize; /**< Optional local endpoint policy. */
    bool require_security; /**< Require secure origin and delivery, including
                              local paths. */
    xlink_transform_fn
        seal; /**< Outbound single-association or multiplexed provider. */
    xlink_transform_fn
        open;               /**< Inbound provider; validates before callback. */
    void* security_context; /**< Private provider storage. */
    xlink_traffic_stats_t*
        stats; /**< Optional admitted TX and delivered RX counters. */
} xlink_node_config_t;

/** \brief           A distinct packet port, driven by its platform owner. */
typedef struct {
    uint8_t id;          /**< Stable ID in 0..254. */
    uint32_t max_packet; /**< Complete network packet MTU after binding
                            adaptation. */
    xlink_transmit_fn
        transmit;        /**< Whole-packet handoff in runtime poll context. */
    void* context;       /**< Borrowed interface state. */
    uint16_t max_queued; /**< Ordinary ingress or routed-unicast queue limit;
                            zero inherits. */
    xlink_traffic_stats_t*
        stats; /**< Optional successful ingress and egress counters. */
} xlink_interface_t;

/** \brief           Unicast range, default (0,0), or explicit multicast egress.
 *                   Shortest matching range wins, then lowest metric. */
typedef struct {
    uint16_t first;
    uint16_t last;
    uint8_t interface_id;
    uint8_t metric;
    uint32_t next_hop;
} xlink_route_t;

/** \brief           Size class for queued packet storage, supplied in any
 * order. */
typedef struct {
    uint32_t packet_size; /**< Maximum complete encoded packet in bytes. */
    uint16_t count;       /**< Slots in this class. */
    bool feedback_only;   /**< Reserve this particular size class for
                             ACK/RESPONSE. */
} xlink_queue_class_t;

/** \brief           Runtime storage and immutable deployment. Node descriptors
 *                   are copied. Interfaces, routes and group lists are
 * borrowed. */
typedef struct {
    const xlink_node_config_t* nodes;
    size_t node_count;
    size_t node_capacity; /**< Zero selects node_count. */
    const xlink_interface_t* interfaces;
    size_t interface_count;
    const xlink_route_t* routes;
    size_t route_count;
    const xlink_queue_class_t* queues;
    size_t queue_class_count;
    uint16_t reserved_feedback; /**< Dedicated slots for ACK and RESPONSE. */
    uint32_t queue_lifetime_ms; /**< Maximum age in ms from first poll; zero
                                   disables expiry. */
    uint16_t
        reserved_urgent;     /**< Free slots reserved for priorities 0 and 1. */
    uint8_t priority_burst;  /**< Serve oldest ready packet after this burst;
                                zero selects 8. */
    bool forward;            /**< Enable transit forwarding on this runtime. */
    size_t learned_capacity; /**< Slots for locally installed expiring unicast
                                routes. */
    size_t group_history;    /**< Recent group identities used for transit
                                duplicate suppression. */
    uint32_t group_lifetime_ms; /**< Group history retention, below 2^31 ms. */
} xlink_runtime_config_t;

/** \brief           Saturating counters for admission, service and congestion.
 */
typedef struct {
    uint32_t submitted;
    uint32_t received;
    uint32_t delivered;
    uint32_t transmitted;
    uint32_t forwarded;
    uint32_t duplicates;
    uint32_t dropped;
    uint32_t backpressure;
    uint16_t queued;
    uint16_t high_watermark;
} xlink_runtime_stats_t;

/** \brief           Measure exact target-ABI storage and alignment in bytes.
 *                   Output values are committed after full validation. */
xlink_status_t xlink_runtime_requirements(const xlink_runtime_config_t* config,
                                          size_t* bytes, size_t* alignment);

/** \brief           Initialize in exclusive aligned storage disjoint from all
 * inputs. The output handle is assigned only on success. */
xlink_status_t xlink_runtime_init(const xlink_runtime_config_t* config,
                                  void* workspace, size_t bytes,
                                  xlink_runtime_t** out);

/** \brief           End all runtime borrows and discard queued work. Owner
 *                   must first stop ingress and quiesce asynchronous drivers.
 */
xlink_status_t xlink_runtime_destroy(xlink_runtime_t* runtime);

/** \brief           Register a node in a preallocated slot. BUSY drains old
 * traffic using this identity. On failure the registry is unchanged. Call from
 * the serialized owner. */
xlink_status_t xlink_runtime_add_node(xlink_runtime_t* runtime,
                                      const xlink_node_config_t* node);

/** \brief           Remove a node and its queued unicast/local sends. Caller
 *                   separately closes the service and delivery state. */
xlink_status_t xlink_runtime_remove_node(xlink_runtime_t* runtime, uint16_t id);

/** \brief           Copy an application packet into bounded queues. Source and
 *                   session must match an active local node. Successful
 * admission releases all input borrows. Safe from receive callbacks. */
xlink_status_t xlink_runtime_send(xlink_runtime_t* runtime,
                                  const xlink_msg_t* message);

/** \brief           Submit one complete ingress packet from the actual
 * neighbor. On success the caller may immediately reuse the buffer. */
xlink_status_t xlink_runtime_ingress(xlink_runtime_t* runtime,
                                     uint8_t interface_id,
                                     uint32_t previous_hop,
                                     const uint8_t* packet, size_t size);

/** \brief           Run at most budget callback/egress attempts using monotonic
 *                   milliseconds. Zero only advances the clock. BUSY retains
 *                   unicast work for another poll; hard errors retire that
 * work. Processed receives the number of attempts on return. */
xlink_status_t xlink_runtime_poll(xlink_runtime_t* runtime, uint32_t now_ms,
                                  size_t budget, size_t* processed);

/** \brief           Query the next relative poll delay in milliseconds. False
 *                   means no pending work; the owner merges driver/timer
 * events. */
bool xlink_runtime_deadline(const xlink_runtime_t* runtime, uint32_t now_ms,
                            uint32_t* delay_ms);

/** \brief           Install or replace a trusted, locally provisioned unicast
 *                   route. Lifetime is in [1, 2^31) ms from now_ms. */
xlink_status_t xlink_runtime_learn(xlink_runtime_t* runtime,
                                   const xlink_route_t* route, uint32_t now_ms,
                                   uint32_t lifetime_ms);

/** \brief           Atomically replace the trusted learned route set. Count
 * zero withdraws all learned routes. Static routes remain available. Errors
 * leave routing state and the runtime clock untouched. */
xlink_status_t xlink_runtime_replace_learned(xlink_runtime_t* runtime,
                                             const xlink_route_t* routes,
                                             size_t count, uint32_t now_ms,
                                             uint32_t lifetime_ms);

/** \brief           Report physical link availability from the serialized
 * owner. A down interface immediately leaves route selection. Retry
 *                   backpressure from a driver does not change this fact. */
xlink_status_t xlink_runtime_interface_set_up(xlink_runtime_t* runtime,
                                              uint8_t interface_id, bool up);

/** \brief           Copy the current runtime counters under the owner's
 * serialization. */
xlink_status_t xlink_runtime_stats(const xlink_runtime_t* runtime,
                                   xlink_runtime_stats_t* out);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_RUNTIME_H */
