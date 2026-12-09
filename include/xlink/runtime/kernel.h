/**
 * \file            kernel.h
 * \brief           Heap-free, single-owner local communication kernel
 * \author          X-Gen Lab
 */
#ifndef XLINK_RUNTIME_KERNEL_H
#define XLINK_RUNTIME_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Local operations admitted by the static Flow manifest. */
typedef enum {
    XLINK_KERNEL_SAMPLE = 1,
    XLINK_KERNEL_REQUEST = 3,
    XLINK_KERNEL_RESPONSE = 4
} xlink_kernel_kind_t;

/** \brief Admitted logical traffic class. Link scheduling belongs to the
 * binding. */
typedef enum {
    XLINK_KERNEL_CRITICAL = 0,
    XLINK_KERNEL_REALTIME,
    XLINK_KERNEL_TRANSACTIONAL,
    XLINK_KERNEL_BACKGROUND
} xlink_kernel_class_t;

/** \brief Node lifecycle as observed by its owner. */
typedef enum {
    XLINK_KERNEL_UNBOUND = 0,
    XLINK_KERNEL_ACTIVE,
    XLINK_KERNEL_QUIESCING,
    XLINK_KERNEL_DRAINED,
    XLINK_KERNEL_ABSENT
} xlink_kernel_state_t;

/** \brief Local RPC record identity. A successful RESPONSE uses outcome zero.
 * REQUEST uses outcome zero and the source's generation as requester.
 * The owner of the higher-level transaction matches and settles responses.
 */
typedef struct {
    uint64_t message_id;
    uint64_t requester_generation;
    uint64_t transaction_id;
    uint8_t outcome;
} xlink_kernel_rpc_t;

/** \brief Submission or delivered view. Quantities are bytes and monotonic
 * microseconds. SAMPLE uses sequence and a null rpc. RPC uses rpc and
 * sequence zero. expires_us is required exactly for a timed Flow. The
 * caller derives it from the source's original acquisition time in the
 * local clock domain. All inputs are borrowed until submit returns. All
 * callback views, including their pointed-to values, expire upon return.
 */
typedef struct {
    uint64_t source_generation;
    uint64_t target_generation;
    uint32_t sequence;
    const xlink_kernel_rpc_t* rpc;
    const uint64_t* expires_us;
    const uint8_t* data;
    uint16_t size;
} xlink_kernel_message_t;

typedef struct xlink_kernel_flow xlink_kernel_flow_t;

/** \brief Synchronous endpoint adoption in a later owner step. A handler that
 * stages work copies its input and checks the deadline again at final use.
 * Submission on another available Flow and node quiescence are allowed.
 */
typedef void (*xlink_kernel_receive_fn)(void* context,
                                        const xlink_kernel_flow_t* flow,
                                        const xlink_kernel_message_t* message);

/** \brief A deployment-bound route and its single receiving endpoint.
 * Node and endpoint addresses are nonzero within the runtime's domain.
 * A Flow ID identifies one authorized directed operation; schema IDs are
 * nonzero. Distinct Flow IDs on one endpoint have independent quotas and
 * SAMPLE cursors. Size is the exact payload length (zero admits an empty
 * record). SAMPLE window is the proven maximum advance, strictly below half
 * range. RPC uses window zero. Endpoints and Flow identities stay fixed until
 * deinit. The owning product accounts for the bounded callback duration.
 */
struct xlink_kernel_flow {
    uint32_t id;
    uint16_t source;
    uint16_t source_endpoint;
    uint16_t destination;
    uint16_t destination_endpoint;
    uint16_t schema;
    uint16_t size;
    uint32_t window;
    uint8_t kind;
    uint8_t traffic_class;
    bool timed;
    xlink_kernel_receive_fn receive;
    void* context;
};

/** \brief Static local node slot. The caller sets id before init; generation
 * and all other members are private. A retired generation remains fenced while
 * unbound.
 */
typedef struct {
    uint16_t id;
    uint64_t generation;
    uint8_t phase;
    uint8_t held;
} xlink_kernel_node_t;

/** \brief Storage dedicated to one Flow in manifest order. The caller supplies
 * data and capacity, one rpc record only for RPC, and one u64 expiry only
 * for timed Flows. Writable regions must be disjoint and live through
 * deinit. Remaining fields are private. No RPC identity or deadline value
 * is reserved by an untimed SAMPLE.
 */
typedef struct {
    uint8_t* data;
    uint16_t capacity;
    xlink_kernel_rpc_t* rpc;
    uint64_t* expires_us;
    uint32_t sequence;
    uint8_t source_index;
    uint8_t target_index;
    uint8_t flags;
} xlink_kernel_slot_t;

/** \brief Caller-supplied non-reentrant monotonic microsecond clock. */
typedef uint64_t (*xlink_kernel_clock_fn)(void* context);

/** \brief Immutable deployment in a single trust and address domain.
 * The nodes array has node_count entries; flows and slots each have
 * flow_count entries. Nodes, slots and their backing stores belong to
 * exactly one runtime. The product partitions (domain, node) across executors
 * before activation and fences the old owner before migration. The config,
 * tables and contexts outlive their runtime.
 * Supply now for timed Flows. Untimed operations never read it.
 */
typedef struct {
    uint16_t domain;
    xlink_kernel_node_t* nodes;
    uint8_t node_count;
    const xlink_kernel_flow_t* flows;
    xlink_kernel_slot_t* slots;
    uint8_t flow_count;
    xlink_kernel_clock_fn now;
    void* clock_context;
    /** The last peer_count nodes are remote generation references. The
     * preceding nodes are owned by this runtime. Zero makes every node local.
     * A peer destination has a null receive handler and empty slot storage. */
    uint8_t peer_count;
} xlink_kernel_config_t;

/** \brief Caller-owned runtime. Zero-initialize once before first init.
 * All operations and reads are serialized by one executor. Members are private.
 */
typedef struct {
    const xlink_kernel_config_t* config;
    uint16_t cursor;
    bool stepping;
} xlink_kernel_t;

/** \brief Snapshot of an active Flow binding. The Flow is borrowed from
 * the immutable deployment. Both generations must be fenced on later use. */
typedef struct {
    const xlink_kernel_flow_t* flow;
    uint64_t source_generation;
    uint64_t target_generation;
    uint16_t domain;
    bool source_peer;
    bool target_peer;
} xlink_kernel_binding_t;

/** \brief Describe a Flow with two active generations. Failure preserves out.
 */
xlink_status_t xlink_kernel_describe(const xlink_kernel_t* kernel,
                                     uint32_t flow_id,
                                     xlink_kernel_binding_t* out);

/** \brief Check exclusive (domain, node) ownership before publishing a
 * deployment. Supply every current owner together with the candidate.
 * The product serializes publication and fences and removes the old owner
 * before a migration. The empty partition is valid.
 * Returns XLINK_INVALID for malformed manifest tables or zero addresses and
 * XLINK_DUPLICATE for a repeated claim. Reads only immutable manifest fields.
 * Each runtime validates its own Flow bindings and storage during init.
 */
xlink_status_t
xlink_kernel_check_partition(const xlink_kernel_config_t* const* configs,
                             size_t count);

/** \brief Validate all addresses, bindings, capacities and dedicated storage,
 * then initialize all nodes as UNBOUND. Failure publishes no partial state.
 */
xlink_status_t xlink_kernel_init(xlink_kernel_t* kernel,
                                 const xlink_kernel_config_t* config);

/** \brief Release the deployment after every node is UNBOUND. Products fence
 * old callers before reclaiming or reinitializing storage.
 */
xlink_status_t xlink_kernel_deinit(xlink_kernel_t* kernel);

/** \brief Activate a manifest node with a trusted strictly increasing nonzero
 * generation. The product guarantees uniqueness across runtime restarts.
 */
xlink_status_t xlink_kernel_bind(xlink_kernel_t* kernel, uint16_t node,
                                 uint64_t generation);

/** \brief Close both submission and delivery for this generation. Pending
 * copies involving either endpoint are cancelled by step. Repeat is safe.
 */
xlink_status_t xlink_kernel_quiesce(xlink_kernel_t* kernel, uint16_t node,
                                    uint64_t generation);

/** \brief Release a DRAINED binding. Returns BUSY while storage or an
 * endpoint callback is still owned; siblings retain independent quotas.
 */
xlink_status_t xlink_kernel_unbind(xlink_kernel_t* kernel, uint16_t node,
                                   uint64_t generation);

/** \brief Observe a node or ABSENT for an unknown address or inactive runtime.
 */
xlink_kernel_state_t xlink_kernel_state(const xlink_kernel_t* kernel,
                                        uint16_t node);

/** \brief Atomically copy a local message for a selected Flow. An accepted
 * SAMPLE may replace an undelivered SAMPLE; a borrowed/running slot or a
 * pending RPC returns BUSY. Duplicate SAMPLE returns DUPLICATE, old or
 * ambiguous returns DENIED, an excessive forward gap returns EXHAUSTED
 * and fences new samples until either node is rebound. An already accepted
 * sample retains its slot. Expiry at equality returns TIMEOUT.
 * A failed call never consumes caller bytes or advances the cursor.
 */
xlink_status_t xlink_kernel_submit(xlink_kernel_t* kernel, uint32_t flow_id,
                                   const xlink_kernel_message_t* message);

/** \brief Copy an admitted remote-source Flow to its local destination.
 * The authorized transport owner checks the link, mapping and representation.
 * The kernel enforces direction, current generations, schema, time, order
 * and slot capacity. first_us is the original first frame ingress time on
 * the kernel clock. A timed Flow rejects future ingress observations. */
xlink_status_t xlink_kernel_ingress(xlink_kernel_t* kernel, uint32_t flow_id,
                                    const xlink_kernel_message_t* message,
                                    uint64_t first_us);

/** \brief Observe immediate work without consuming it. M2 has no delayed
 * timers. A false result lets the owner wait for an external submission.
 */
bool xlink_kernel_ready(const xlink_kernel_t* kernel);

/** \brief Observe the dedicated slot at a zero-based Flow table position.
 * A ready result sets the exclusive deadline or UINT64_MAX for untimed work.
 * False preserves deadline. Node retirement is serviced by kernel_step.
 */
bool xlink_kernel_flow_ready(const xlink_kernel_t* kernel, uint8_t index,
                             uint64_t* deadline_us);

/** \brief Dispatch or discard one queued local Flow slot. Uses the same
 * final expiry and ownership checks as kernel_step. An idle slot returns
 * NOT_FOUND. Reentry returns BUSY. The shared scan position is unchanged.
 */
xlink_status_t xlink_kernel_step_flow(xlink_kernel_t* kernel, uint8_t index);

/** \brief Consume at most budget items, reporting the actual count. One
 * item delivers or discards one queued record, or marks one node DRAINED.
 * A zero budget is observational. Recursive step returns BUSY and zero
 * work. A timed record reads the clock again immediately before delivery.
 */
xlink_status_t xlink_kernel_step(xlink_kernel_t* kernel, size_t budget,
                                 size_t* worked);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_RUNTIME_KERNEL_H */
