/**
 * \file            stream.h
 * \brief           Bounded stop-and-wait byte streams
 * \author          X-Gen Lab
 */
#ifndef XLINK_MESSAGING_STREAM_H
#define XLINK_MESSAGING_STREAM_H

#include <xlink/messaging/port.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Activation of a logical node endpoint. */
typedef struct {
    uint64_t generation;
    uint16_t node;
    uint16_t endpoint;
} xlink_stream_peer_t;

/** \brief Synchronous storage operations. write borrows its input through the
 * call. BUSY has no observable effect and permits retry. Any other non-OK
 * status terminates the stream. finish returns OK only after the service's
 * verification and required commit. Callbacks cannot reenter stream mutations.
 */
typedef struct {
    xlink_status_t (*write)(void* context, uint32_t offset, const uint8_t* data,
                            uint16_t size);
    xlink_status_t (*finish)(void* context, uint32_t total);
} xlink_stream_receive_t;

/** \brief Immutable, trusted unicast deployment for one direction and Stream
 * ID. Use the same ID on both ends and never reuse it in that direction in the
 * same pair of generations. Production management must validate authority,
 * transfer and content identity before selecting a resume_offset. IDs are
 * allocated from the local node's shared identity. receive is NULL at the
 * sender. Each side dedicates max_block bytes of disjoint storage. The
 * receiver retains the last complete block for duplicate comparison. Offset,
 * total, credit and window count bytes. Time values count microseconds.
 * The positive residence_us bounds each handoff. history_us covers the
 * remote retry and residence bounds; configure at least idle_us plus
 * residence_us with the same bounds on both ends.
 */
typedef struct {
    xlink_messaging_identity_t* identity;
    xlink_messaging_send_fn send;
    void* send_context;
    const xlink_stream_receive_t* receive;
    void* receive_context;
    uint8_t* buffer;
    xlink_stream_peer_t local;
    xlink_stream_peer_t remote;
    uint64_t stream_id;
    uint32_t total;
    uint32_t resume_offset;
    uint32_t window;
    uint32_t initial_credit;
    uint32_t retry_us;
    uint32_t idle_us;
    uint32_t residence_us;
    uint32_t history_us;
    uint16_t max_block;
    uint16_t domain;
    uint8_t traffic_class;
    uint8_t max_attempts;
} xlink_stream_config_t;

/** \brief Observable stream phases. */
typedef enum {
    XLINK_STREAM_IDLE,
    XLINK_STREAM_OPENING,
    XLINK_STREAM_ACTIVE,
    XLINK_STREAM_FINISHING,
    XLINK_STREAM_FINISHED,
    XLINK_STREAM_STOPPED
} xlink_stream_phase_t;

/** \brief Receiver prefix or sender's confirmed prefix and absolute limit.
 * outcome belongs to a FINISHED or STOPPED stream. Nonterminal streams
 * report BUSY. The receiver's next offset represents accepted bytes.
 */
typedef struct {
    uint32_t next;
    uint32_t limit;
    xlink_stream_phase_t phase;
    xlink_status_t outcome;
} xlink_stream_progress_t;

/** \brief Caller-owned context. Zero-initialize once. Fields are private.
 * One owner serializes all calls using a nondecreasing clock. The immutable
 * deployment and its storage remain live until deinit. Restart by binding a
 * fresh generation and the product's verified durable checkpoint.
 */
typedef struct {
    const xlink_stream_config_t* config;
    uint64_t idle_at;
    uint64_t due_at;
    uint64_t history_through;
    uint64_t send_id;
    uint64_t reserved_id;
    uint32_t next;
    uint32_t limit;
    uint32_t advertised_next;
    uint32_t advertised_limit;
    uint16_t block_size;
    uint8_t phase;
    uint8_t code;
    uint8_t attempts;
    bool queued;
    bool reserved;
    bool in_callback;
    xlink_status_t outcome;
} xlink_stream_t;

/** \brief Validate a static reservation. Invalid config leaves stream idle. */
xlink_status_t xlink_stream_init(xlink_stream_t* stream,
                                 const xlink_stream_config_t* config);

/** \brief Start the configured transmission. Only the sender calls open. */
xlink_status_t xlink_stream_open(xlink_stream_t* stream, uint64_t now_us);

/** \brief Copy one positive-sized block at the current sender prefix. BUSY
 * leaves input with the caller. A credit wait can schedule a bounded probe. */
xlink_status_t xlink_stream_write(xlink_stream_t* stream, const uint8_t* data,
                                  uint16_t size, uint64_t now_us);

/** \brief Advance the receiver's absolute credit. Equal limits are idempotent.
 * The configured window bounds distance from the current receive prefix. */
xlink_status_t xlink_stream_grant(xlink_stream_t* stream, uint32_t limit,
                                  uint64_t now_us);

/** \brief Request FIN after the whole object has been acknowledged. */
xlink_status_t xlink_stream_finish(xlink_stream_t* stream, uint64_t now_us);

/** \brief Stop locally immediately. An active stream attempts an ABORT while
 * its terminal history is retained. The status does not prove remote receipt.
 */
xlink_status_t xlink_stream_cancel(xlink_stream_t* stream, uint64_t now_us);

/** \brief Admit a decoded record on the authorized path. Checks the complete
 * static binding before touching any application data. Payload is borrowed
 * through return. BUSY preserves unaccepted input for retry. */
xlink_status_t xlink_stream_accept(xlink_stream_t* stream,
                                   const xlink_canonical_record_t* record,
                                   uint64_t now_us);

/** \brief Advance a timer or try one queued send through the copying port.
 * Returns NOT_FOUND when idle. Sends that see backpressure wait retry_us. */
xlink_status_t xlink_stream_step(xlink_stream_t* stream, uint64_t now_us);

/** \brief Query the next wake from a timer or send. Any ready work returns
 * now_us. When no work is pending leave wake_us untouched and return false. */
bool xlink_stream_next(const xlink_stream_t* stream, uint64_t now_us,
                       uint64_t* wake_us);

/** \brief Snapshot the prefix, limit and terminal evidence. */
xlink_status_t xlink_stream_progress(const xlink_stream_t* stream,
                                     xlink_stream_progress_t* out);

/** \brief Release an unused context or one past its inclusive history. An
 * active context or terminal state with live history returns BUSY. */
xlink_status_t xlink_stream_deinit(xlink_stream_t* stream, uint64_t now_us);

#ifdef __cplusplus
}
#endif

#endif /* XLINK_MESSAGING_STREAM_H */
