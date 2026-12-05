/**
 * \file            codec.h
 * \brief           Candidate A research types and borrowed-buffer contracts
 * \author          X-Gen Lab
 */
#ifndef XLINK_M1_CODEC_H
#define XLINK_M1_CODEC_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    M1_OK,
    M1_LENGTH,
    M1_CAPACITY,
    M1_CRC,
    M1_FIELDS,
    M1_TLV,
    M1_UNSUPPORTED,
    M1_MAPPING,
    M1_SCHEMA,
    M1_GENERATION,
    M1_CAPABILITY,
    M1_FORMAT,
    M1_UNBOUND,
    M1_DUPLICATE,
    M1_AMBIGUOUS,
    M1_STALE,
    M1_GAP,
    M1_HOPS
} m1_result;

typedef enum { M1_SAMPLE = 1, M1_REQUEST = 3, M1_RESPONSE = 4 } m1_kind;

enum { M1_SCHEMA_VELOCITY_I16 = 1 };

typedef struct {
    uint16_t domain, source, destination, source_endpoint, destination_endpoint;
    uint8_t kind, traffic_class;
    uint64_t source_generation, target_generation;
    uint32_t flow;
    uint16_t schema;
} m1_identity;

/** One directed deployment binding. Requirements beyond this profile reject it.
 */
typedef struct {
    m1_identity id;
    uint16_t payload_size;
    uint8_t required_capabilities;
} m1_binding;

/** The payload is borrowed from the supplied record or local storage. */
typedef struct {
    m1_identity id;
    uint64_t message_id, requester_generation, transaction_id;
    uint32_t sequence;
    uint8_t outcome;
    uint16_t payload_size;
    const uint8_t* payload;
} m1_message;

typedef struct {
    uint32_t key, max_advance;
    uint8_t priority, active;
} m1_channel;

typedef struct {
    uint32_t identifier;
    uint8_t data[8];
} m1_frame;

/**
 * Inputs and outputs are disjoint; a nonzero payload size requires storage.
 * Failure leaves all caller outputs intact. Decode returns a borrowed payload
 * valid while the input remains unchanged; the caller performs final adoption.
 */
m1_result m1_encode(const m1_binding* binding, const m1_message* message,
                    size_t limit, uint8_t* out, size_t capacity,
                    size_t* written);
m1_result m1_decode(const m1_binding* binding, const uint8_t* pdu, size_t size,
                    size_t limit, m1_message* message);
m1_result m1_wrap(const uint8_t* pdu, size_t size, size_t limit,
                  uint8_t remaining, uint8_t* out, size_t capacity);
m1_result m1_forward(const uint8_t* envelope, size_t size, size_t limit,
                     uint8_t* out, size_t capacity);
m1_result m1_local_hop(const m1_binding* binding, const uint8_t* envelope,
                       size_t size, size_t limit, m1_message* message);

/** The exact frame format and optional last accepted cursor are driver inputs.
 */
m1_result m1_compact_decode(const m1_binding* binding,
                            const m1_channel* channel, uint32_t identifier,
                            uint8_t extended_data, const uint8_t* data,
                            size_t size, const uint32_t* previous,
                            m1_message* message);
m1_result m1_compact_encode(const m1_binding* binding,
                            const m1_channel* channel,
                            const m1_message* message, m1_frame* frame);

/**
 * Compare two admitted messages. The owner checks that the request is still
 * pending, its binding is active and its deadline has not passed.
 */
int m1_matches(const m1_message* request, const m1_message* response);

#endif
