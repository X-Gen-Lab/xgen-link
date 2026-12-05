/**
 * \file            uart.h
 * \brief           Bounded UART octet framing and COPY handoffs
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_UART_UART_H
#define XLINK_BINDINGS_UART_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <xlink/transport/record.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Worst-case encoded bytes for a nonempty record.
 * Each record octet and each of four little-endian CRC32C octets can expand
 * to two octets. One additional end delimiter is required. Errors preserve
 * capacity, including when the result exceeds the target's size_t.
 */
xlink_status_t xlink_uart_capacity(uint16_t max_record, size_t* capacity);

/** \brief Encode one nonempty record in disjoint storage. The record and
 * its CRC32C use SLIP escapes C0 to DB DC and DB to DB DD, then a trailing
 * C0 delimiter. Errors preserve output and written. Both spans are borrowed
 * for the call only.
 */
xlink_status_t xlink_uart_encode(const uint8_t* data, uint16_t size,
                                 uint8_t* output, size_t capacity,
                                 size_t* written);

/** \brief Static receiver configuration. Supply at least max_record + 4
 * bytes of workspace. residence_us is the exclusive maximum interval from
 * the first framed octet to acceptance. A single owner serializes operation.
 */
typedef struct {
    uint8_t* storage;
    size_t capacity;
    uint16_t max_record;
    uint32_t residence_us;
    xlink_record_accept_fn accept;
    void* context;
} xlink_uart_rx_config_t;

/** \brief Caller-owned receiver, zero before its first init.
 * Members are private. Configuration and storage remain valid through
 * deinit. The staged record is stable while an accept callback returns BUSY.
 */
typedef struct {
    const xlink_uart_rx_config_t* config;
    uint64_t now_us;
    uint64_t first_us;
    uint64_t deadline_us;
    size_t used;
    uint16_t ready;
    bool escaped;
    bool dropping;
    bool calling;
} xlink_uart_rx_t;

/** \brief Bind one receiver to its private workspace.
 * Invalid configuration leaves both receiver and workspace unchanged.
 */
xlink_status_t xlink_uart_rx_init(xlink_uart_rx_t* rx,
                                  const xlink_uart_rx_config_t* config);

/** \brief Consume exactly the returned prefix, up to one record or error.
 * observed_us is the earliest local arrival anchor of this chunk. Reuse it
 * for any unconsumed suffix. A completed BUSY offer is retried before
 * reading new input, and that retry reports zero newly consumed octets.
 * Input and consumed spans must remain disjoint from the private workspace.
 * An empty input retries or expires previous work. After a framing error,
 * bytes through the next delimiter can be skipped for resynchronization.
 * The caller selects a bounded input length for each owner step.
 */
xlink_status_t xlink_uart_rx_feed(xlink_uart_rx_t* rx, const uint8_t* data,
                                  size_t size, uint64_t observed_us,
                                  uint64_t now_us, size_t* consumed);

/** \brief Discard staged input after fencing the provider and its owner.
 * Any callback in progress returns BUSY and leaves the receiver intact.
 */
xlink_status_t xlink_uart_rx_deinit(xlink_uart_rx_t* rx);

/** \brief Nonblocking COPY of an octet prefix. OK sets written in the
 * range [1, size]. BUSY and other failures consume zero. On every return
 * the provider has completed its last access to the supplied span. An
 * asynchronous driver can copy to its own storage to fulfill this contract.
 */
typedef xlink_status_t (*xlink_uart_write_fn)(void* context,
                                              const uint8_t* data, size_t size,
                                              size_t* written);

/** \brief Static sender configuration. Supply the worst-case framed
 * capacity for max_record. Storage and configuration live through deinit.
 */
typedef struct {
    uint8_t* storage;
    size_t capacity;
    uint16_t max_record;
    xlink_uart_write_fn write;
    void* context;
} xlink_uart_tx_config_t;

/** \brief One caller-owned frame in flight, zero before its first init.
 * Members are private. A single owner serializes submission and stepping.
 */
typedef struct {
    const xlink_uart_tx_config_t* config;
    uint64_t now_us;
    uint64_t deadline_us;
    size_t end;
    size_t offset;
    bool aborting;
    bool calling;
} xlink_uart_tx_t;

/** \brief Bind a sender on an isolated byte stream and caller workspace. */
xlink_status_t xlink_uart_tx_init(xlink_uart_tx_t* tx,
                                  const xlink_uart_tx_config_t* config);

/** \brief Copy a record and its deadline into the free staging slot.
 * Compatible with xlink_record_submit_fn. The source data and staging slot
 * must be disjoint. BUSY consumes neither data nor a framing slot.
 */
xlink_status_t xlink_uart_tx_submit(void* context, const xlink_record_t* record,
                                    uint64_t now_us);

/** \brief Attempt one prefix COPY or expire a record. Completing the final
 * prefix only confirms that the provider copied the octets. An expired or
 * failed record with a copied prefix is fenced by a DB C0 abort sequence
 * before another record can begin. A pending abort remains eligible after
 * the discarded record's deadline. An idle sender returns NOT_FOUND.
 */
xlink_status_t xlink_uart_tx_step(xlink_uart_tx_t* tx, uint64_t now_us);

/** \brief Cancel staged transmission. Any copied prefix is fenced by a
 * pending abort sequence. NOT_FOUND indicates no staged record.
 */
xlink_status_t xlink_uart_tx_cancel(xlink_uart_tx_t* tx);

/** \brief Whether a staged record or its abort still needs service. */
bool xlink_uart_tx_pending(const xlink_uart_tx_t* tx);

/** \brief Release idle transport state. BUSY requires finishing service or
 * cancelling the record and copying the abort first. If the line is lost,
 * use xlink_uart_tx_discard with documented bilateral isolation evidence.
 * The product drains the provider or proves line isolation before rebinding.
 */
xlink_status_t xlink_uart_tx_deinit(xlink_uart_tx_t* tx);

/** \brief Product evidence for retiring a disconnected stream.
 * old_path_fenced means the old provider is stopped, its last accesses are
 * complete, and no queued or in-flight octets can cross into the new binding.
 * peer_rx_reset means the peer cleared or retired its old receive state.
 */
typedef struct {
    bool old_path_fenced;
    bool peer_rx_reset;
} xlink_uart_isolation_t;

/** \brief Retire a sender on a proven isolated line, including an unsendable
 * abort or a partially staged record. Proof is borrowed only for the call.
 * Missing evidence returns DENIED and preserves the slot. A callback in
 * progress returns BUSY. Success clears software state without I/O and
 * requires a new init on an isolated stream before further submission.
 */
xlink_status_t xlink_uart_tx_discard(xlink_uart_tx_t* tx,
                                     const xlink_uart_isolation_t* proof);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_UART_UART_H */
