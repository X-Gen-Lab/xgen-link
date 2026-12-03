/**
 * \file            messaging.h
 * \brief           Per-node reliable messages, RPC, subscriptions and streams
 * \author          X-Gen Lab
 */
#ifndef XLINK_MESSAGING_H
#define XLINK_MESSAGING_H

#include <xlink/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Single-owner delivery engine in caller-supplied storage.
 *                   Callbacks run synchronously. Defer calls that change the
 *                   same engine until the outer callback has returned. */
typedef struct xlink_messenger xlink_messenger_t;

#define XLINK_EXT_RESULT    0x01U
#define XLINK_EXT_TIMESTAMP 0x02U

/** \brief           Atomically copy or consume a message before returning OK.
 *                   The emitter must enqueue and may not reenter the engine. */
typedef xlink_status_t (*xlink_emit_fn)(void* context,
                                        const xlink_msg_t* message);

/** \brief           Accept a borrowed message synchronously. BUSY or NO_SPACE
 *                   leaves the application unchanged and allows redelivery. */
typedef xlink_status_t (*xlink_message_fn)(void* context,
                                           const xlink_msg_t* message,
                                           uint32_t now_ms);

/** \brief           Write the result into reply and set its exact length.
 *                   All pointers expire on return. BUSY/NO_SPACE may retry
 *                   and must leave the service unchanged. Other errors become
 *                   terminal RPC results. */
typedef xlink_status_t (*xlink_rpc_handler_fn)(void* context,
                                               const xlink_msg_t* request,
                                               uint8_t* reply, size_t capacity,
                                               size_t* length);

/** \brief           Called once after a submitted transaction settles.
 *                   A response is borrowed only during this callback; timeout,
 *                   cancellation and successful transport ACK pass NULL. */
typedef void (*xlink_completion_fn)(void* context, xlink_status_t result,
                                    const xlink_msg_t* response);

/** \brief           Static request handler selected by exact service port. */
typedef struct {
    uint16_t port;
    xlink_rpc_handler_fn handle;
    void* context;
} xlink_service_entry_t;

/** \brief           DATA or EVENT reception at a port. A zero source matches
 *                   all sources. Latest-only subscriptions select one source.
 *                   Nonzero max_age_ms requires synchronized millisecond clocks
 *                   and XLINK_EXT_TIMESTAMP on the sender. */
typedef struct {
    uint16_t source;
    uint16_t port;
    uint8_t type;
    bool latest_only;
    uint32_t max_age_ms;
    xlink_message_fn receive;
    void* context;
} xlink_subscription_t;

/** \brief           Node incarnation, table capacities in slots and byte
 *                   limits for retained data. Zero slots disable that resource.
 *                   Callback contexts and const tables live through shutdown;
 *                   the engine copies this descriptor. Times are monotonic
 *                   milliseconds below 2^31. Configure peer history for at
 *                   least the remote retry horizon plus network transit time.
 */
typedef struct {
    uint16_t node;
    uint32_t session;
    xlink_emit_fn emit;
    void* emit_context;
    uint16_t pending_count;
    uint16_t history_count;
    uint16_t peer_count;
    uint16_t max_payload;
    uint16_t max_reply;
    uint32_t retry_ms;
    uint32_t timeout_ms;
    uint32_t history_ms;
    bool stop_and_wait;   /**< Single outstanding reliable send per peer in both
                             directions. */
    uint8_t max_attempts; /**< Includes the first accepted send. */
    const xlink_service_entry_t* services;
    size_t service_count;
    xlink_rpc_handler_fn default_service;
    void* default_service_context;
    const xlink_subscription_t* subscriptions;
    size_t subscription_count;
    xlink_message_fn on_message;
    void* message_context;
} xlink_messaging_config_t;

/** \brief           Per-send policy. A NULL options pointer selects priority
 *                   4 and 16 hops. Request and stream operations always request
 *                   reliable unicast delivery. Timestamp uses send time in ms.
 */
typedef struct {
    uint8_t priority;
    uint8_t hops;
    bool reliable;
    bool secure;
    bool timestamp;
    xlink_completion_fn complete;
    void* context;
} xlink_send_options_t;

#define XLINK_SEND_OPTIONS_INIT                                                \
    { 4U, 16U, false, false, false, NULL, NULL }

/** \brief           Saturating node-level counters for Advanced and Full. */
typedef struct {
    uint32_t submitted;
    uint32_t received;
    uint32_t retransmissions;
    uint32_t timeouts;
    uint32_t duplicates;
    uint16_t pending;
    uint16_t high_watermark;
} xlink_messaging_stats_t;

/** \brief           Read this node's delivery counters in its owner context.
 *                   Profiles without counters return UNSUPPORTED. */
xlink_status_t xlink_messaging_stats(const xlink_messenger_t* messenger,
                                     xlink_messaging_stats_t* out);

/** \brief           Read the number of new identities left in this session
 *                   (0..65536). Accepted sends and first ACKs/responses use
 *                   one each. Retries and cached replies reuse their identity.
 *                   This single-owner snapshot reserves nothing. Call between
 *                   engine operations. A callback on a live engine receives
 *                   BUSY. A failed query leaves the output unchanged. */
xlink_status_t
xlink_messaging_remaining_sequences(const xlink_messenger_t* messenger,
                                    uint32_t* remaining);

/** \brief           Size/alignment for this ABI and deployment. Outputs are
 *                   written together on success and use bytes. */
xlink_status_t
xlink_messaging_requirements(const xlink_messaging_config_t* config,
                             size_t* bytes, size_t* alignment);

/** \brief           Start one node incarnation in aligned static storage.
 *                   Select a new session after sequence exhaustion or restart.
 */
xlink_status_t xlink_messaging_init(const xlink_messaging_config_t* config,
                                    void* workspace, size_t bytes,
                                    xlink_messenger_t** out);

/** \brief           End all borrows and settle remaining work with CANCELLED.
 *                   Detach the runtime receive callback before freeing storage.
 */
xlink_status_t xlink_messaging_destroy(xlink_messenger_t* messenger);

/** \brief           Emit adapter for an xlink_runtime_t context. */
xlink_status_t xlink_messaging_emit_runtime(void* context,
                                            const xlink_msg_t* message);

/** \brief           Runtime node RX callback after Wire validation and local
 *                   policy. Receives borrowed plaintext in the owner context.
 */
xlink_status_t xlink_messaging_receive(void* context,
                                       const xlink_msg_t* message,
                                       uint32_t now_ms);

/** \brief           Submit DATA. All bytes may be reused after return. On OK
 *                   sequence, if provided, receives the transaction ID. */
xlink_status_t xlink_messaging_send(xlink_messenger_t* messenger,
                                    uint16_t destination, uint16_t port,
                                    const void* payload, size_t size,
                                    const xlink_send_options_t* options,
                                    uint32_t now_ms, uint16_t* sequence);

/** \brief           Submit a reliable RPC and await its correlated response.
 *                   Retries reuse the request identity. Poll advances timeout.
 */
xlink_status_t xlink_request_async(xlink_messenger_t* messenger,
                                   uint16_t destination, uint16_t port,
                                   const void* payload, size_t size,
                                   const xlink_send_options_t* options,
                                   uint32_t now_ms, uint16_t* sequence);

/** \brief           Publish one EVENT to a node, group, or broadcast. Reliable
 *                   publication targets one unicast node. */
xlink_status_t xlink_publish(xlink_messenger_t* messenger, uint16_t destination,
                             uint16_t topic, const void* payload, size_t size,
                             const xlink_send_options_t* options,
                             uint32_t now_ms, uint16_t* sequence);

/** \brief           Submit a reliable STREAM block with a little-endian
 *                   32-bit byte offset preceding its data. Completion indicates
 *                   receiver acceptance. File durability is a service contract.
 */
xlink_status_t xlink_stream_write(xlink_messenger_t* messenger,
                                  uint16_t destination, uint16_t port,
                                  uint32_t offset, const void* data,
                                  size_t size,
                                  const xlink_send_options_t* options,
                                  uint32_t now_ms, uint16_t* sequence);

/** \brief           Interpret a received STREAM block. Data is borrowed from
 *                   the message; outputs are unchanged on failure. */
xlink_status_t xlink_stream_read(const xlink_msg_t* message, uint32_t* offset,
                                 const uint8_t** data, size_t* size);

/** \brief           Cancel a local outstanding transaction, settling it once.
 *                   The remote operation may already have completed. */
xlink_status_t xlink_messaging_cancel(xlink_messenger_t* messenger,
                                      uint16_t sequence);

/** \brief           Explicitly admit a peer incarnation. The first reliable
 *                   or freshness-tracked exchange can bind an unknown peer.
 *                   Reliable work from a different incarnation requires a new
 *                   explicit binding. Best-effort discovery can announce it.
 *                   Outstanding sends to the previous incarnation return BUSY.
 */
xlink_status_t xlink_messaging_bind_peer(xlink_messenger_t* messenger,
                                         uint16_t peer, uint32_t session);

/** \brief           Set an admitted peer's TX payload ceiling in bytes and
 *                   transaction limit in slots from deployment or discovery.
 *                   Zero slots permits best-effort traffic only. A change that
 *                   would invalidate an outstanding send returns BUSY. */
xlink_status_t xlink_messaging_limit_peer(xlink_messenger_t* messenger,
                                          uint16_t peer, uint16_t max_payload,
                                          uint16_t max_pending);

/** \brief           Release a peer slot after its sends have settled. Drain
 *                   old traffic before admitting an untrusted first incarnation
 *                   or provision its replacement explicitly. */
xlink_status_t xlink_messaging_close_peer(xlink_messenger_t* messenger,
                                          uint16_t peer);

/** \brief           Service at most budget timeout, retransmit or deferred
 *                   feedback operations. Stores the number performed in used.
 *                   Calls for one engine are serialized by its owner. */
xlink_status_t xlink_messaging_poll(xlink_messenger_t* messenger,
                                    uint32_t now_ms, size_t budget,
                                    size_t* used);

/** \brief           Query time to the next retry or timeout without advancing
 *                   the engine. No scheduled work returns false. */
bool xlink_messaging_deadline(const xlink_messenger_t* messenger,
                              uint32_t now_ms, uint32_t* delay_ms);

#ifdef __cplusplus
}
#endif

#endif /* XLINK_MESSAGING_H */
