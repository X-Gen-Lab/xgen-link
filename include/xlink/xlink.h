/**
 * \file            xlink.h
 * \brief           Static application assembly for samples and reliable work
 * \author          X-Gen Lab
 */
#ifndef XLINK_XLINK_H
#define XLINK_XLINK_H

#include <xlink/messaging/delivery.h>
#include <xlink/messaging/stream.h>
#include <xlink/runtime/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief The static reliable-delivery engine of one local node. */
typedef struct {
    xlink_delivery_t* state;
    const xlink_delivery_config_t* config;
} xlink_runtime_delivery_t;

/** \brief Application Flow ID mapped to one outgoing EVENT or RPC binding. */
typedef struct {
    uint32_t id;
    uint8_t delivery;
    uint8_t binding;
} xlink_runtime_reliable_t;

/** \brief One statically reserved Stream, indexed by its application Flow ID.
 */
typedef struct {
    xlink_stream_t* state;
    const xlink_stream_config_t* config;
    uint32_t id;
} xlink_runtime_stream_t;

/** \brief Borrowed static deployment and caller-owned storage.
 * node_generations is in kernel node order, with one trusted nonzero
 * generation per node. sample_sequences is writable and in kernel Flow
 * order, with one sender cursor per entry. A zero count needs no array.
 * A node shares its identity allocator across its reliable engines.
 * Distinct nodes use distinct allocators. All referenced storage outlives
 * the runtime and is exclusively owned or immutable as declared by its
 * component. The product assigns fresh generations and fences its providers
 * before reusing the same memory in a new deployment.
 * The optional now accessor defaults to kernel->now. If both are present
 * they name the same clock and context. Reliability and Streams need a
 * clock; entirely untimed local samples may omit it. Supply send_sample for
 * remote sample sources. It admits an owned copy according to the static path.
 */
typedef struct {
    const xlink_kernel_config_t* kernel;
    const uint64_t* node_generations;
    uint32_t* sample_sequences;
    const xlink_runtime_delivery_t* deliveries;
    const xlink_runtime_reliable_t* reliable;
    const xlink_runtime_stream_t* streams;
    xlink_kernel_clock_fn now;
    void* clock_context;
    xlink_messaging_send_fn send_sample;
    void* send_context;
    uint8_t delivery_count;
    uint8_t reliable_count;
    uint8_t stream_count;
} xlink_config_t;

/** \brief Caller-owned application runtime. Zero-initialize before first use.
 * One executor gives every call its order and owns all referenced instances.
 * Port and application callbacks may enqueue work for later execution.
 * Recursive runtime calls return BUSY. Fields are private.
 */
typedef struct {
    const xlink_config_t* config;
    xlink_kernel_t kernel;
    uint64_t now_us;
    uint16_t cursor;
    bool calling;
    bool quiesced;
    bool closing;
} xlink_t;

/** \brief Validate the assembly, bind the declared generations and activate.
 * Failed initialization installs no active components. Provision source
 * identities and initialize mutable component storage before calling.
 */
xlink_status_t xlink_init(xlink_t* runtime, const xlink_config_t* config);

/** \brief Publish one untimed SAMPLE using the declared Flow and next
 * sequence. OK admits a copy and advances the sequence. The payload is
 * borrowed through return. A local recipient runs on a later owner step.
 */
xlink_status_t xlink_publish(xlink_t* runtime, uint32_t flow_id,
                             const uint8_t* payload, uint16_t size);

/** \brief Publish on a timed SAMPLE Flow. expires_us is the original
 * exclusive expiry, expressed in the owner's monotonic microseconds from
 * source acquisition. Resubmission must preserve that expiry.
 */
xlink_status_t xlink_publish_until(xlink_t* runtime, uint32_t flow_id,
                                   const uint8_t* payload, uint16_t size,
                                   uint64_t expires_us);

/** \brief Queue a reliable EVENT for the named Flow. Exclusive deadline is
 * in local monotonic microseconds. Failure preserves the token and payload.
 */
xlink_status_t xlink_event_send(xlink_t* runtime, uint32_t flow_id,
                                const uint8_t* payload, uint16_t size,
                                uint64_t deadline_us,
                                xlink_delivery_token_t* token);

/** \brief Queue a request for the named RPC Flow. Terminal completion is
 * reported to that binding's callback. Failure preserves the token.
 */
xlink_status_t xlink_rpc_call(xlink_t* runtime, uint32_t flow_id,
                              const uint8_t* payload, uint16_t size,
                              uint64_t deadline_us,
                              xlink_delivery_token_t* token);

/** \brief Commit the result of a request previously accepted at node.
 * Use the history token delivered to this node's request callback. The
 * product may resolve accepted work while the runtime is closing.
 */
xlink_status_t xlink_rpc_reply(xlink_t* runtime, uint16_t node,
                               xlink_delivery_token_t request, uint8_t outcome,
                               const uint8_t* payload, uint16_t size);

/** \brief Cancel local waiting for an outstanding EVENT or RPC at node.
 * Use the same node that issued the token. The callback reports a single
 * terminal result; remote effects retain their original transaction identity.
 */
xlink_status_t xlink_cancel(xlink_t* runtime, uint16_t node,
                            xlink_delivery_token_t operation);

/** \brief Start the named preconfigured sender Stream. */
xlink_status_t xlink_runtime_stream_open(xlink_t* runtime, uint32_t flow_id);

/** \brief Copy one block under the named Stream's available byte credit. */
xlink_status_t xlink_runtime_stream_write(xlink_t* runtime, uint32_t flow_id,
                                          const uint8_t* payload,
                                          uint16_t size);

/** \brief Extend a receiver Stream's absolute byte credit. */
xlink_status_t xlink_runtime_stream_grant(xlink_t* runtime, uint32_t flow_id,
                                          uint32_t limit);

/** \brief Request FIN for the named sender Stream. */
xlink_status_t xlink_runtime_stream_finish(xlink_t* runtime, uint32_t flow_id);

/** \brief Cancel a named Stream. Its terminal history retains its lease. */
xlink_status_t xlink_runtime_stream_cancel(xlink_t* runtime, uint32_t flow_id);

/** \brief Read the named Stream's phase, prefix, credit and outcome. */
xlink_status_t xlink_runtime_stream_progress(xlink_t* runtime, uint32_t flow_id,
                                             xlink_stream_progress_t* out);

/** \brief Offer a borrowed, decoded record from an admitted path.
 * The transport, router or security edge validates the representation and
 * the configured ingress trust, identity, and lifetime before this call.
 * Timed SAMPLE uses first_us and an exclusive original sample_expires_us
 * on this runtime's clock. The other operations pass NULL for that pointer.
 * Delivery and Stream rules check endpoint identities and adopt within
 * their ownership contracts; work callbacks can run before return.
 */
xlink_status_t xlink_ingress(xlink_t* runtime,
                             const xlink_canonical_record_t* record,
                             uint64_t first_us,
                             const uint64_t* sample_expires_us);

/** \brief Rotate across components and perform at most budget due items.
 * A zero budget is observational. The count includes blocked transport
 * attempts; their component arranges the next retry. Driver polling and
 * physical completion stay with the platform owner.
 */
xlink_status_t xlink_step(xlink_t* runtime, size_t budget, size_t* worked);

/** \brief Read the earliest due local work, in monotonic microseconds.
 * A ready item yields the current clock reading. An idle deployment gives
 * NOT_FOUND. External readiness and driver events can wake the owner sooner.
 */
xlink_status_t xlink_next_deadline(xlink_t* runtime, uint64_t* wake_us);

/** \brief Select one generated Flow slot, Delivery instance or Stream. */
typedef enum {
    XLINK_RUNTIME_FLOW = 0,
    XLINK_RUNTIME_DELIVERY,
    XLINK_RUNTIME_STREAM
} xlink_runtime_service_t;

/** \brief Observe one static service position. On true, ready_us identifies
 * the earliest service and deadline_us orders held SAMPLEs with an expiry.
 * Untimed work uses UINT64_MAX. The owner supplies current monotonic time.
 */
bool xlink_runtime_service_next(const xlink_t* runtime,
                                xlink_runtime_service_t service, uint8_t index,
                                uint64_t now_us, uint64_t* ready_us,
                                uint64_t* deadline_us);

/** \brief Attempt one item from the named service. This path consumes no
 * other Flow or engine's credit. Idle work returns NOT_FOUND. The same
 * reentrancy, expiry and application callback contracts apply as in step.
 */
xlink_status_t xlink_runtime_service_step(xlink_t* runtime,
                                          xlink_runtime_service_t service,
                                          uint8_t index);

/** \brief Close new sample, transaction and Stream admission. Idempotent for
 * this incarnation. Existing feedback and application completions can be
 * serviced until drain starts. The runtime and its storage remain bound.
 */
xlink_status_t xlink_runtime_quiesce(xlink_t* runtime);

/** \brief Retire accepted work after quiesce, retaining the runtime binding.
 * BUSY preserves accepted application work or Stream history and permits
 * owner progress. The product fences platform accesses before deinit.
 */
xlink_status_t xlink_runtime_drain(xlink_t* runtime);

/** \brief Close admission, quiesce local nodes and retire owned work. The
 * product fences new platform callbacks and releases platform borrows at
 * their original last-access boundary. BUSY retains the runtime while
 * accepted application work or a Stream history remains. Complete that
 * work, advance time and service retained Stream feedback, then call again.
 */
xlink_status_t xlink_deinit(xlink_t* runtime);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_XLINK_H */
