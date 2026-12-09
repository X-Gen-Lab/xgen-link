/**
 * \file            router.h
 * \brief           Static Canonical forwarding, local delivery and group trees
 * \author          X-Gen Lab
 */
#ifndef XLINK_NETWORK_ROUTER_H
#define XLINK_NETWORK_ROUTER_H

#include <stdbool.h>
#include <xlink/base/requirements.h>
#include <xlink/codec/canonical.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Logical ingress/egress for an application inside this router. */
#define XLINK_ROUTER_LOCAL UINT8_MAX
/** \brief Bit selecting local origin in an ingress mask. Link indexes 0..30
 * select the other bits. */
#define XLINK_ROUTER_LOCAL_ORIGIN UINT32_C(0x80000000)

/** \brief A neighbor on one interface with an admitted Canonical record limit.
 * The pair (interface_id, peer) must be unique. shared_bus permits sending
 * back out the ingress interface to a different neighbor that also opts in.
 * trusted indicates the product's authenticated or physically trusted mapping.
 */
typedef struct {
    uint16_t interface_id;
    uint16_t peer;
    uint16_t max_record;
    bool shared_bus;
    bool trusted;
} xlink_router_link_t;

/** \brief Initial and current link availability. A nonzero generation
 * identifies one isolated binding. An optional exclusive lease and bound
 * cover the admitted transmit path in local monotonic microseconds. After
 * init, use router link operations to change these members.
 */
typedef struct {
    uint64_t generation;
    uint64_t expires_us;
    uint32_t service_us;
    bool up;
} xlink_router_link_state_t;

/** \brief Deferred local delivery. Record and payload are borrowed until
 * return. BUSY publishes nothing and allows retry. Each other status is
 * terminal. For group delivery, destination retains the group identifier.
 */
typedef xlink_status_t (*xlink_router_local_fn)(
    void* context, const xlink_canonical_record_t* record, uint64_t now_us);

/** \brief A locally owned unicast node. Ownership persists when inactive.
 * The callback authorizes endpoint/Schema after the router checks the Flow
 * and active generation. Init leaves this table intact. Set the generation
 * and active state after init only via set_node.
 */
typedef struct {
    xlink_router_local_fn accept;
    void* context;
    uint64_t generation;
    uint16_t node;
    bool active;
} xlink_router_node_t;

/** \brief One preadmitted direction and message kind, selected by kind,
 * addresses and endpoint pair. Destination is an inclusive unicast range or
 * one exact group ID. A nonzero source_generation pins the remote activation.
 * ingress allows only the listed trusted neighbors and/or local origin.
 * max_record includes the whole hop envelope. max_residence_us bounds this
 * router's queue time. The product admits path timing, rates and capacity.
 * Protected unicast transit requires AUTH and may require SOURCE_CLOCK.
 * Both permissions select END envelope geometry. The router does not
 * authenticate those fields. Protected local delivery uses a security edge.
 */
typedef struct {
    uint64_t source_generation;
    uint32_t id;
    uint32_t ingress;
    uint32_t max_residence_us;
    uint16_t source;
    uint16_t source_endpoint;
    uint16_t destination_first;
    uint16_t destination_last;
    uint16_t destination_endpoint;
    uint16_t max_record;
    uint8_t kind;
    uint8_t traffic_class;
    uint8_t requirements;
} xlink_router_flow_t;

/** \brief One preadmitted egress for the flow index. The inclusive range
 * (0,0) is default. A nonzero expires_us is an exclusive monotonic lease.
 * Stable id is nonzero and unique. Lower cost wins after address specificity.
 */
typedef struct {
    uint64_t expires_us;
    uint16_t first;
    uint16_t last;
    uint16_t cost;
    uint16_t id;
    uint8_t flow;
    uint8_t link;
} xlink_router_route_t;

/** \brief One downstream neighbor or numbered local node. node must be zero
 * on a remote branch. The router never reflects a packet to its ingress peer.
 */
typedef struct {
    uint16_t node;
    uint8_t link;
} xlink_router_branch_t;

/** \brief One forwarding tree per admitted group Flow. generation is the
 * group deployment generation carried in Canonical's target generation.
 * Keep dedup entries through residence_us from the first accepted copy.
 */
typedef struct {
    const xlink_router_branch_t* branches;
    uint64_t generation;
    uint32_t residence_us;
    uint8_t flow;
    uint8_t branch_count;
} xlink_router_group_t;

/** \brief Dedicated storage for one copy in flight. Supply data and capacity.
 * The remaining members are private. Each egress holds a separate copy.
 */
typedef struct {
    uint8_t* data;
    uint64_t generation;
    uint64_t deadline_us;
    uint64_t due_us;
    uint16_t capacity;
    uint16_t size;
    uint8_t node_index;
    uint8_t link;
    uint8_t flow;
    bool reserved;
} xlink_router_slot_t;

/** \brief Caller-owned group dedup storage. Members are private. */
typedef struct {
    uint64_t generation;
    uint64_t serial;
    uint64_t retain_us;
    uint16_t group;
    uint16_t source;
    uint8_t kind;
    uint8_t flow;
} xlink_router_seen_t;

/** \brief Offer a record for synchronous COPY admission to the next link.
 * OK transfers the copied work, BUSY consumes nothing, and other statuses
 * terminate this queued attempt. The router's copy expires on return. The
 * deadline is absolute and exclusive. No callback may reenter the router.
 */
typedef xlink_status_t (*xlink_router_send_fn)(
    void* context, const xlink_router_link_t* link, uint64_t generation,
    const uint8_t* data, uint16_t size, uint64_t deadline_us);

/** \brief Optional notification of each queued branch's final disposition.
 * OK means next-hop admission or local acceptance. link is the manifest
 * index, or XLINK_ROUTER_LOCAL with a nonzero node. The callback may not
 * reenter. It never owns data and does not prove end-to-end completion.
 */
typedef void (*xlink_router_report_fn)(void* context, uint32_t flow_id,
                                       uint8_t link, uint16_t node,
                                       xlink_status_t status);

/** \brief One immutable deployment, serialized by a single owner. Arrays,
 * slot data and callback contexts outlive the router. Writable storage remains
 * disjoint from all other manifest storage. A router owns just one domain.
 */
typedef struct {
    const xlink_router_link_t* links;
    xlink_router_link_state_t* link_states;
    xlink_router_node_t* nodes;
    const xlink_router_flow_t* flows;
    const xlink_router_route_t* routes;
    const xlink_router_group_t* groups;
    xlink_router_slot_t* slots;
    xlink_router_seen_t* seen;
    xlink_router_send_fn send;
    void* send_context;
    xlink_router_report_fn report;
    void* report_context;
    uint32_t retry_us;
    uint16_t domain;
    uint8_t link_count;
    uint8_t node_count;
    uint8_t flow_count;
    uint8_t route_count;
    uint8_t group_count;
    uint8_t slot_count;
    uint8_t seen_count;
} xlink_router_config_t;

/** \brief Zero before first init. Current time is monotonic microseconds.
 * Members are private. The owner serializes every operation.
 */
typedef struct {
    const xlink_router_config_t* config;
    uint64_t now_us;
    uint8_t cursor;
    bool calling;
} xlink_router_t;

/** \brief Validate the static deployment before opening admission. Failed
 * initialization leaves all caller-owned storage unchanged.
 */
xlink_status_t xlink_router_init(xlink_router_t* router,
                                 const xlink_router_config_t* config,
                                 uint64_t now_us);

/** \brief Borrow one trusted complete envelope until return. The input link
 * index/generation come from the transport binding. Local origin uses
 * XLINK_ROUTER_LOCAL and generation zero. Deadline is the input's original
 * absolute expiry in the owner clock. The input is disjoint from every
 * router slot. OK admits copied branches. BUSY and
 * other failures retain no input. Group dedup does not affect unicast RPC.
 */
xlink_status_t xlink_router_ingress(xlink_router_t* router, uint8_t link,
                                    uint64_t generation, const uint8_t* data,
                                    uint16_t size, uint64_t deadline_us,
                                    uint64_t now_us);

/** \brief Attempt up to budget items in round-robin order. A retry, successful
 * handoff or retirement uses one budget item. Each slot is visited once per
 * call. A busy branch retains the exact same bytes and original queue expiry.
 */
xlink_status_t xlink_router_step(xlink_router_t* router, uint64_t now_us,
                                 size_t budget, size_t* worked);

/** \brief Report the earliest scheduled retry or expiry. False preserves wake.
 * Also recheck after link, node or admission events.
 */
bool xlink_router_next(const xlink_router_t* router, uint64_t now_us,
                       uint64_t* wake_us);

/** \brief Close a current generation, or activate a strictly newer generation
 * from closed. The product establishes isolation and new path admission.
 * Closing leaves accepted old work on its original path to be failed by step.
 */
xlink_status_t xlink_router_set_link(xlink_router_t* router, uint8_t link,
                                     uint64_t generation, bool up,
                                     uint64_t now_us);

/** \brief Open a strictly newer link with an admitted exclusive lease and
 * an upper bound for egress service in local microseconds. The product
 * proves all enabled flows against the isolated carrier. An exact repeat
 * of the current admission is idempotent. Updating its lease requires
 * a newly isolated generation. Queued work retains its original expiry.
 */
xlink_status_t xlink_router_admit_link(xlink_router_t* router, uint8_t link,
                                       uint64_t generation, uint64_t expires_us,
                                       uint32_t service_us, uint64_t now_us);

/** \brief Close a local binding or activate a newer generation from closed.
 * The manifest's node remains locally owned while inactive.
 */
xlink_status_t xlink_router_set_node(xlink_router_t* router, uint16_t node,
                                     uint64_t generation, bool active,
                                     uint64_t now_us);

/** \brief Close and report remaining work as cancelled. All callbacks and
 * router copies finish before return. The product drains lower-layer copies
 * and excludes old ingress before reinitializing or reusing the manifest.
 */
xlink_status_t xlink_router_stop(xlink_router_t* router, uint64_t now_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_NETWORK_ROUTER_H */
