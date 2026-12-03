/**
 * \file            canonical.h
 * \brief           Encode and inspect Canonical A single-hop records
 * \author          X-Gen Lab
 */
#ifndef XLINK_CODEC_CANONICAL_H
#define XLINK_CODEC_CANONICAL_H

#include <stddef.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Complete Canonical A representation octet, including its version. */
typedef enum {
    XLINK_CANONICAL_SAMPLE = 0xa1,
    XLINK_CANONICAL_EVENT = 0xa2,
    XLINK_CANONICAL_REQUEST = 0xa3,
    XLINK_CANONICAL_RESPONSE = 0xa4,
    XLINK_CANONICAL_ACK = 0xa5,
    XLINK_CANONICAL_STREAM = 0xa6,
    XLINK_CANONICAL_GROUP_SAMPLE = 0xa7,
    XLINK_CANONICAL_GROUP_EVENT = 0xa8
} xlink_canonical_kind_t;

/** \brief Completion stage carried in a reliable EVENT acknowledgment. */
typedef enum {
    XLINK_CANONICAL_RECEIVED = 1,
    XLINK_CANONICAL_DELIVERED = 2
} xlink_canonical_ack_stage_t;

/** \brief Stream operations. Only DATA carries application bytes. */
typedef enum {
    XLINK_CANONICAL_STREAM_OPEN = 1,
    XLINK_CANONICAL_STREAM_DATA = 2,
    XLINK_CANONICAL_STREAM_ACK = 3,
    XLINK_CANONICAL_STREAM_FIN = 4,
    XLINK_CANONICAL_STREAM_FIN_ACK = 5,
    XLINK_CANONICAL_STREAM_ABORT = 6,
    XLINK_CANONICAL_STREAM_PROBE = 7
} xlink_canonical_stream_operation_t;

/** \brief Immutable RPC identity. The requester is the source generation of a
 * REQUEST or the destination generation of a RESPONSE. */
typedef struct {
    uint64_t message_id;
    uint64_t requester_generation;
    uint64_t transaction_id;
} xlink_canonical_rpc_t;

/** \brief OPEN carries the starting offset and total length. ACK carries the
 * contiguous receive offset and credit limit. DATA, FIN and FIN_ACK carry
 * only an offset. ABORT and PROBE carry zero in both positions. */
typedef struct {
    uint64_t message_id;
    uint64_t stream_id;
    uint32_t offset;
    uint32_t limit;
} xlink_canonical_stream_t;

/** \brief Logical fields of a complete hop envelope. Group kinds use the
 * corresponding SAMPLE or EVENT identity. For a group, destination is the
 * group number and target_generation is its deployment generation. The
 * payload borrows schema-encoded bytes. An empty payload needs no storage. */
typedef struct {
    uint64_t source_generation;
    uint64_t target_generation;

    union {
        uint32_t sequence;
        xlink_canonical_rpc_t rpc;

        struct {
            uint64_t message_id;
        } event;

        struct {
            uint64_t message_id;
            uint64_t reference; /**< Original EVENT Message ID. */
        } ack;

        xlink_canonical_stream_t stream;
    } identity;

    const uint8_t* payload;
    uint16_t payload_size;
    uint16_t domain;
    uint16_t source;
    uint16_t destination;
    uint16_t source_endpoint;
    uint16_t destination_endpoint;
    uint8_t kind;
    uint8_t traffic_class;
    uint8_t remaining_hops;
    /** RESPONSE outcome (zero for success), ACK stage or STREAM operation.
     * Ignored when encoding SAMPLE, EVENT, their group forms and REQUEST. */
    uint8_t code;
} xlink_canonical_record_t;

/** \brief Validated metadata of one complete hop envelope. For SAMPLE and
 * GROUP_SAMPLE, serial is the u32 sequence widened to u64. Other kinds use
 * the source's Message ID. The group kinds use a group destination and
 * deployment generation. The view owns no bytes or receive responsibility.
 */
typedef struct {
    uint64_t source_generation;
    uint64_t target_generation;
    uint64_t serial;
    size_t size;
    uint16_t domain;
    uint16_t source;
    uint16_t destination;
    uint16_t source_endpoint;
    uint16_t destination_endpoint;
    uint8_t kind;
    uint8_t traffic_class;
    uint8_t remaining_hops;
} xlink_canonical_hop_t;

/** \brief Compute encoded bytes including all mandatory TLVs and both CRCs.
 * The full u16 payload range is supported when its envelope fits size_t. An
 * unrepresentable size returns NO_SPACE, an unknown kind returns UNSUPPORTED.
 * An ACK with payload returns INVALID. Failure preserves record_size. */
xlink_status_t xlink_canonical_size(uint8_t kind, uint16_t payload_size,
                                    size_t* record_size);

/** \brief Encode into disjoint caller storage. Node and endpoint addresses,
 * domain and both generations must be nonzero. Traffic classes range from 0
 * to 3. Envelope fields and payload are borrowed for the call. Failure leaves
 * out and written unchanged. */
xlink_status_t xlink_canonical_encode(const xlink_canonical_record_t* record,
                                      uint8_t* out, size_t capacity,
                                      size_t* written);

/** \brief Decode one complete bounded envelope, verifying lengths, both CRCs
 * and mandatory identity fields. Unknown optional TLVs are skipped. Unknown
 * mandatory TLVs, ACK stages or Stream operations return UNSUPPORTED.
 * Unrecognized fixed header
 * or invalid addressing/identity returns DENIED. Failure preserves out.
 * Input and out must be disjoint. On success, payload borrows the input until
 * its owner reuses it. Endpoint authorization and freshness remain separate. */
xlink_status_t xlink_canonical_decode(const uint8_t* wire, size_t size,
                                      xlink_canonical_record_t* out);

/** \brief Inspect a hop envelope for forwarding. Verifies length, both CRCs,
 * addresses, nonzero generations and TLV bounds and order. Unknown
 * mandatory TLVs stay opaque for the destination. Decode and endpoint
 * authorization are still required for local delivery. Input and out must
 * be disjoint. Failure preserves out.
 */
xlink_status_t xlink_canonical_inspect(const uint8_t* wire, size_t size,
                                       xlink_canonical_hop_t* out);

/** \brief Decrement the hop count and rewrite the outer CRC once. The caller
 * owns a byte-identical copy of the successfully inspected record, disjoint
 * from its original inspection result. Use the exact inspected length. An
 * END-protected envelope may use its separately inspected hop metadata.
 * The PDU and its trailing CRC stay immutable. A zero hop count returns
 * DENIED. Wrong size or a stale hop count returns INVALID. Failure preserves
 * the record. A queued retry reuses the resulting bytes.
 */
xlink_status_t xlink_canonical_forward(uint8_t* owned, size_t size,
                                       const xlink_canonical_hop_t* validated);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_CODEC_CANONICAL_H */
