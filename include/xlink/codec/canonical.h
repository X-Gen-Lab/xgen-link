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
    XLINK_CANONICAL_REQUEST = 0xa3,
    XLINK_CANONICAL_RESPONSE = 0xa4
} xlink_canonical_kind_t;

/** \brief Immutable RPC identity. The requester is the source generation of a
 * REQUEST or the destination generation of a RESPONSE. The supported response
 * carries the successful outcome, zero. */
typedef struct {
    uint64_t message_id;
    uint64_t requester_generation;
    uint64_t transaction_id;
} xlink_canonical_rpc_t;

/** \brief Logical fields of a complete hop envelope. Use identity.sequence
 * for SAMPLE and identity.rpc for REQUEST or successful RESPONSE. Payload
 * bytes are already encoded by the application schema. The record borrows
 * this span. An empty payload requires no input storage. */
typedef struct {
    uint64_t source_generation;
    uint64_t target_generation;

    union {
        uint32_t sequence;
        xlink_canonical_rpc_t rpc;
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
} xlink_canonical_record_t;

/** \brief Compute encoded bytes including all mandatory TLVs and both CRCs.
 * The full u16 payload range is supported when its envelope fits size_t. An
 * unrepresentable size returns NO_SPACE, an unknown kind returns UNSUPPORTED.
 * Failure preserves record_size. */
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
 * mandatory TLVs or outcomes return UNSUPPORTED. Unrecognized fixed header
 * or invalid addressing/identity returns DENIED. Failure preserves out.
 * Input and out must be disjoint. On success, payload borrows the input until
 * its owner reuses it. Endpoint authorization and freshness remain separate. */
xlink_status_t xlink_canonical_decode(const uint8_t* wire, size_t size,
                                      xlink_canonical_record_t* out);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_CODEC_CANONICAL_H */
