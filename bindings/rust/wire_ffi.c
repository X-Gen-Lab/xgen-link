/**
 * \file            wire_ffi.c
 * \brief           Fixed-width Rust ABI for the installed XLink codec
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/wire.h>

/* A Rust caller never allocates a C SDK object or crosses a C enum ABI. */
typedef struct {
    uint32_t session;
    uint16_t source;
    uint16_t destination;
    uint16_t port;
    uint16_t sequence;
    uint8_t kind;
    uint8_t priority;
    uint8_t hops;
    uint8_t flags;
} rust_header_t;

_Static_assert(sizeof(rust_header_t) == 16U, "unexpected Rust header ABI");
_Static_assert(XLINK_WIRE_VERSION == 1U && XLINK_REFERENCE_SIZE == 8U,
               "unsupported XLink SDK wire constants");
_Static_assert(XLINK_DATA == 1 && XLINK_REQUEST == 2 && XLINK_RESPONSE == 3 &&
                   XLINK_EVENT == 4 && XLINK_STREAM == 5 && XLINK_ACK == 6 &&
                   XLINK_F_RELIABLE == 8U && XLINK_F_SECURE == 16U,
               "unsupported XLink SDK kinds or flags");
_Static_assert(XLINK_OK == 0 && XLINK_INVALID == 1 && XLINK_NO_SPACE == 2 &&
                   XLINK_NOT_FOUND == 4 && XLINK_UNSUPPORTED == 5 &&
                   XLINK_CORRUPT == 9,
               "unsupported XLink SDK wire status codes");

uint8_t xlink_rust_encode(const rust_header_t* h, const uint8_t* extensions,
                          uint8_t ext_size, const uint8_t* payload,
                          uint16_t payload_size, uint8_t* output,
                          size_t capacity, size_t* written) {
    const xlink_msg_t message = {.session = h->session,
                                 .source = h->source,
                                 .destination = h->destination,
                                 .port = h->port,
                                 .sequence = h->sequence,
                                 .type = h->kind,
                                 .priority = h->priority,
                                 .hops = h->hops,
                                 .flags = h->flags,
                                 .extensions = extensions,
                                 .extensions_len = ext_size,
                                 .payload = payload,
                                 .payload_len = payload_size};
    return (uint8_t)xlink_wire_encode(&message, output, capacity, written);
}

uint8_t xlink_rust_decode(const uint8_t* input, size_t size, rust_header_t* h,
                          size_t ranges[4]) {
    xlink_msg_t message;
    xlink_status_t status = xlink_wire_decode(input, size, &message);
    if (status == XLINK_OK) {
        *h = (rust_header_t){.session = message.session,
                             .source = message.source,
                             .destination = message.destination,
                             .port = message.port,
                             .sequence = message.sequence,
                             .kind = message.type,
                             .priority = message.priority,
                             .hops = message.hops,
                             .flags = message.flags};
        /* Reborrow both spans from the caller's original Rust slice. */
        ranges[0] = message.extensions_len == 0U
                        ? 0U
                        : (size_t)(message.extensions - input);
        ranges[1] = message.extensions_len;
        ranges[2] =
            message.payload_len == 0U ? 0U : (size_t)(message.payload - input);
        ranges[3] = message.payload_len;
    }
    return (uint8_t)status;
}

uint8_t xlink_rust_reference(uint8_t kind, const uint8_t* extensions,
                             uint8_t ext_size, uint32_t* session,
                             uint16_t* sequence) {
    const xlink_msg_t message = {
        .type = kind, .extensions = extensions, .extensions_len = ext_size};
    return (uint8_t)xlink_wire_get_reference(&message, session, sequence);
}
