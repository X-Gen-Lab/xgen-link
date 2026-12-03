/**
 * \file            bindings.h
 * \brief           Bounded physical link envelopes and packet admission
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_H
#define XLINK_BINDINGS_H

#include <xlink/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief           Admit one immutable packet from a link-local neighbor
 * \details         Consume or copy before return. BUSY rejects admission.
 *                  Calls are serialized by the application owner.
 */
typedef xlink_status_t (*xlink_link_receive_fn)(void* context,
                                                uint32_t neighbor,
                                                const uint8_t* packet,
                                                size_t size);

/** \brief           Copy or consume all bytes before returning success. */
typedef xlink_status_t (*xlink_link_write_fn)(void* context, uint32_t next_hop,
                                              const uint8_t* packet,
                                              size_t size, uint8_t priority);

/** \brief           Delimited serial envelope or reliable ordered byte stream.
 */
typedef enum { XLINK_STREAM_COBS, XLINK_STREAM_LENGTH } xlink_stream_kind_t;

/** \brief           Caller-owned incremental decoder for exactly one stream. */
typedef struct {
    uint8_t* storage;
    size_t capacity;
    size_t mtu;
    size_t count;
    size_t expected;
    size_t ready;
    uint32_t ready_neighbor;
    uint8_t prefix;
    uint8_t prefix_count;
    bool discard;
    xlink_stream_kind_t kind;
} xlink_stream_rx_t;

/** \brief           Worst-case encoded bytes for mtu; zero on invalid/overflow.
 */
size_t xlink_stream_bound(xlink_stream_kind_t kind, size_t mtu);

/**
 * \brief           Initialize one decoder with caller-owned stable storage
 * \details         COBS requires bound(mtu)-1 bytes; length framing needs mtu.
 *                  Reinitialize on disconnect; serialized owner calls only.
 */
xlink_status_t xlink_stream_init(xlink_stream_rx_t* rx,
                                 xlink_stream_kind_t kind, uint8_t* storage,
                                 size_t capacity, size_t mtu);

/**
 * \brief           Frame one nonempty packet in disjoint output storage
 * \details         Reserve bound(size) bytes to guarantee admission. Written
 *                  is set on success. Length prefix and link CRC are LE16.
 */
xlink_status_t xlink_stream_encode(xlink_stream_kind_t kind,
                                   const uint8_t* packet, size_t size,
                                   uint8_t* out, size_t capacity,
                                   size_t* written);

/**
 * \brief           Advance a single stream; consumed counts input bytes
 * \details         BUSY retains the complete packet; retry with remaining input
 *                  or zero bytes. COBS errors consume through the delimiter.
 *                  Invalid TCP length poisons the stream until reinitialized.
 *                  The callback may borrow the packet only until it returns.
 */
xlink_status_t xlink_stream_feed(xlink_stream_rx_t* rx, uint32_t neighbor,
                                 const uint8_t* bytes, size_t size,
                                 size_t* consumed,
                                 xlink_link_receive_fn receive, void* context);

/** \brief           Complete datagram bearer with a negotiated payload MTU. */
typedef struct {
    size_t mtu;
    xlink_link_write_fn write;
    void* context;
} xlink_datagram_t;

/** \brief           Submit one complete link datagram; no partial acceptance.
 */
xlink_status_t xlink_datagram_send(void* adapter, uint32_t next_hop,
                                   const uint8_t* packet, size_t size,
                                   uint8_t priority);

/** \brief           Validate one datagram boundary and dispatch synchronously.
 */
xlink_status_t xlink_datagram_input(size_t mtu, uint32_t neighbor,
                                    const uint8_t* packet, size_t size,
                                    xlink_link_receive_fn receive,
                                    void* context);

/** \brief           Payload bytes for an ATT notification or write command. */
size_t xlink_ble_att_capacity(uint16_t negotiated_att_mtu);

/** \brief           One radio duty-cycle domain and its measured TX state. */
typedef struct {
    xlink_datagram_t bearer;
    uint32_t (*clock_ms)(void* context);
    void* clock_context;
    uint32_t ended_ms;
    uint32_t quiet_ms;
    uint16_t duty_permyriad;
    bool on_air;
} xlink_lora_t;

/**
 * \brief           Limit one radio sub-band to duty_permyriad / 10000
 * \details         Callback clock is monotonic in milliseconds. The product
 *                  selects the region, allowed channels and required limits.
 *                  A bearer must copy/consume a frame before accepting it.
 */
xlink_status_t xlink_lora_init(xlink_lora_t* radio,
                               const xlink_datagram_t* bearer,
                               uint32_t (*clock_ms)(void*), void* clock_context,
                               uint16_t duty_permyriad);

/** \brief           Admit one radio datagram when duty and hardware allow it.
 */
xlink_status_t xlink_lora_send(void* adapter, uint32_t next_hop,
                               const uint8_t* packet, size_t size,
                               uint8_t priority);

/**
 * \brief           Charge actual/conservative on-air ms after radio TX settles
 * \details         A rejected driver write consumes no airtime. On acceptance
 *                  the owner calls this once, also for an aborted transmission.
 *                  Pass zero only when hardware confirms no airtime was used.
 *                  An unrepresentable off-time leaves the transmitter blocked.
 */
xlink_status_t xlink_lora_complete(xlink_lora_t* radio, uint32_t airtime_ms);

/**
 * \brief           Encode a fixed SPI exchange, including idle (size zero)
 * \details         Writes LE16 size, payload, LE16 CRC, then zero padding to
 *                  transaction_size. Packet and transaction must be disjoint.
 */
xlink_status_t xlink_spi_encode(const uint8_t* packet, size_t size,
                                uint8_t* transaction, size_t transaction_size);

/** \brief           Validate one completed SPI transaction before delivery. */
xlink_status_t xlink_spi_input(size_t mtu, uint32_t neighbor,
                               const uint8_t* transaction, size_t size,
                               xlink_link_receive_fn receive, void* context);

/**
 * \brief           RS-485 direction and driver submission operations
 * \details         set_transmit(true) asserts DE. start borrows bytes through
 *                  line_idle, which means the last stop bit left the wire.
 *                  BUSY/other start errors retain no buffer or hardware work.
 */
typedef struct {
    void (*set_transmit)(void* context, bool enabled);
    xlink_status_t (*start)(void* context, const uint8_t* bytes, size_t size);
    bool (*line_idle)(void* context);
} xlink_rs485_ops_t;

/** \brief           Caller-owned single-slot half-duplex transmitter. */
typedef struct {
    const xlink_rs485_ops_t* ops;
    void* context;
    uint8_t* storage;
    size_t capacity;
    size_t size;
    uint32_t setup_us;
    uint32_t turnaround_us;
    uint32_t since;
    uint8_t state;
} xlink_rs485_t;

/** \brief           Configure an idle, receive-mode port; times below 2^31 us.
 */
xlink_status_t xlink_rs485_init(xlink_rs485_t* port,
                                const xlink_rs485_ops_t* ops, void* context,
                                uint8_t* storage, size_t capacity,
                                uint32_t setup_us, uint32_t turnaround_us);

/** \brief           Stage one COBS envelope; runtime TX-compatible callback. */
xlink_status_t xlink_rs485_send(void* adapter, uint32_t next_hop,
                                const uint8_t* packet, size_t size,
                                uint8_t priority);

/**
 * \brief           Advance setup, TX, drain and turnaround using monotonic us
 * \details         A grant starts one staged transmission. The external bus
 *                  owner reserves the bus through turnaround. Poll until idle
 *                  before destroying the port or releasing driver storage.
 */
xlink_status_t xlink_rs485_poll(xlink_rs485_t* port, uint32_t now_us,
                                bool grant);

/** \brief           True while an envelope, driver borrow or guard is pending.
 */
bool xlink_rs485_pending(const xlink_rs485_t* port);

#define XLINK_CAN_BROADCAST UINT16_C(1023)

/** \brief           A 29-bit CAN data frame; size is an actual DLC length. */
typedef struct {
    uint32_t identifier;
    uint8_t size;
    bool fd;
    uint8_t data[64];
} xlink_can_frame_t;

/** \brief           Consume/copy the complete CAN frame or reject with BUSY. */
typedef xlink_status_t (*xlink_can_write_fn)(void* context,
                                             const xlink_can_frame_t* frame);

/** \brief           One retained outgoing transfer per physical interface. */
typedef struct {
    xlink_can_write_fn write;
    void* context;
    uint8_t* storage;
    size_t capacity;
    uint16_t size;
    uint16_t offset;
    uint16_t local;
    uint16_t destination;
    uint8_t channel;
    uint8_t priority;
    uint8_t transfer_id;
    uint8_t frame_size;
} xlink_can_tx_t;

/**
 * \brief           Attach stable TX storage; frame_size is 8 (classic) or 64
 *                  (FD), channel is 0..63, local station is 1..1022.
 */
xlink_status_t xlink_can_tx_init(xlink_can_tx_t* tx, uint16_t local,
                                 uint8_t channel, uint8_t frame_size,
                                 uint8_t* storage, size_t capacity,
                                 xlink_can_write_fn write, void* context);

/** \brief           Stage a packet for next_hop station; serialized owner only.
 */
xlink_status_t xlink_can_send(void* adapter, uint32_t next_hop,
                              const uint8_t* packet, size_t size,
                              uint8_t priority);

/**
 * \brief           Submit at most budget physical frames from the active packet
 * \details         BUSY preserves the cursor. A hard driver error relinquishes
 *                  the local packet; any partial peer assembly expires.
 */
xlink_status_t xlink_can_flush(xlink_can_tx_t* tx, size_t budget);

/** \brief           Reassembly identity and progress for one active transfer.
 */
typedef struct {
    uint32_t key;
    uint32_t neighbor;
    uint32_t started_ms;
    uint16_t size;
    uint16_t offset;
    uint8_t transfer_id;
} xlink_reassembly_slot_t;

/** \brief           Shared, caller-owned single-hop reassembly state. */
typedef struct {
    xlink_reassembly_slot_t* slots;
    uint8_t* arena;
    size_t count;
    uint16_t mtu;
    uint16_t frame_mtu;
    uint32_t timeout_ms;
} xlink_reassembly_t;

/**
 * \brief           Configure bounded reassembly for record bearers
 * \details         Each peer on this bearer uses the configured frame_mtu.
 *                  For BLE, use the negotiated ATT data size. Arena covers
 *                  count*mtu bytes. Timeout starts at first fragment and
 *                  covers local admission, in monotonic ms below 2^31.
 */
xlink_status_t xlink_reassembly_init(xlink_reassembly_t* rx, uint16_t frame_mtu,
                                     uint16_t mtu,
                                     xlink_reassembly_slot_t* slots,
                                     size_t count, uint8_t* arena, size_t bytes,
                                     uint32_t timeout_ms);

/**
 * \brief           Feed one exact, unpadded link record from the given peer
 * \details         OK includes retained completion awaiting local admission.
 *                  BUSY leaves an unaccepted record with the caller.
 */
xlink_status_t xlink_record_input(xlink_reassembly_t* rx, uint32_t now_ms,
                                  uint32_t neighbor, const uint8_t* record,
                                  size_t size, xlink_link_receive_fn receive,
                                  void* context);

/** \brief           Release expired slots and retry completed BUSY deliveries.
 */
xlink_status_t xlink_reassembly_poll(xlink_reassembly_t* rx, uint32_t now_ms,
                                     xlink_link_receive_fn receive,
                                     void* context);

/** \brief           One full packet and one frame scratch, both caller-owned.
 */
typedef struct {
    xlink_link_write_fn write;
    void* context;
    uint8_t* packet;
    size_t capacity;
    uint8_t* frame;
    uint16_t frame_mtu;
    uint16_t size;
    uint16_t offset;
    uint32_t next_hop;
    uint8_t priority;
    uint8_t transfer_id;
} xlink_record_tx_t;

/** \brief           Attach fixed packet storage and a disjoint frame_mtu
 * scratch. */
xlink_status_t xlink_record_tx_init(xlink_record_tx_t* tx, uint8_t* packet,
                                    size_t capacity, uint8_t* frame,
                                    uint16_t frame_mtu,
                                    xlink_link_write_fn write, void* context);

/** \brief           Stage one packet for a segmented BLE/LoRa record channel.
 */
xlink_status_t xlink_record_send(void* adapter, uint32_t next_hop,
                                 const uint8_t* packet, size_t size,
                                 uint8_t priority);

/** \brief           Submit up to budget records; BUSY preserves the cursor. */
xlink_status_t xlink_record_flush(xlink_record_tx_t* tx, size_t budget);

/** \brief           Bounded reassembly for one CAN interface. */
typedef struct {
    xlink_reassembly_t assembly;
    uint16_t local;
    uint8_t channel;
} xlink_can_rx_t;

/**
 * \brief           Attach count slots and count*mtu bytes of caller storage
 * \details         The first-frame deadline is positive and below 2^31 ms.
 *                  Slots, contiguous arena and object are exclusive to owner.
 */
xlink_status_t xlink_can_rx_init(xlink_can_rx_t* rx, uint16_t local,
                                 uint8_t channel, uint8_t frame_size,
                                 uint16_t mtu, xlink_reassembly_slot_t* slots,
                                 size_t count, uint8_t* arena,
                                 size_t arena_size, uint32_t timeout_ms);

/**
 * \brief           Accept one frame, filtering channel and destination
 * \details         OK includes a completed packet retained for local delivery.
 *                  BUSY rejects a new transfer with no free slot. Foreign
 *                  frames return NOT_FOUND. Borrowed input expires at return.
 */
xlink_status_t xlink_can_input(xlink_can_rx_t* rx, uint32_t now_ms,
                               const xlink_can_frame_t* frame,
                               xlink_link_receive_fn receive, void* context);

/**
 * \brief           Expire incomplete transfers and retry completed admissions
 * \details         One timeout from START bounds both reassembly and local
 *                  admission. A completion waiting past its deadline expires.
 */
xlink_status_t xlink_can_maintain(xlink_can_rx_t* rx, uint32_t now_ms,
                                  xlink_link_receive_fn receive, void* context);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_H */
