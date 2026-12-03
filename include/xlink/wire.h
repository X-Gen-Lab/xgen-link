/**
 * \file            wire.h
 * \brief           Flagship network packet codec and transaction references
 * \author          X-Gen Lab
 */
#ifndef XLINK_WIRE_H
#define XLINK_WIRE_H

#include "xlink/types.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Offset of the mutable one-byte hop limit. */
#define XLINK_WIRE_HOPS_OFFSET 2U
/** \brief           Bytes in the fixed network packet header. */
#define XLINK_WIRE_HEADER_SIZE 18U
/** \brief           Bytes in the trailing little-endian CRC32C. */
#define XLINK_WIRE_CRC_SIZE 4U
/** \brief           Protocol major encoded in the high nibble of byte zero. */
#define XLINK_WIRE_VERSION 1U
/** \brief           Complete transaction-reference TLV length in bytes. */
#define XLINK_REFERENCE_SIZE 8U
/** \brief           Complete security TLV length in bytes. */
#define XLINK_SECURITY_TLV_SIZE 14U
/** \brief           Bytes in the mandatory tag of a protected packet. */
#define XLINK_AEAD_TAG_SIZE 16U

/**
 * \brief           Validate all fields and return complete packet size in bytes
 * \details         Extension and payload pointers are borrowed for the call.
 *                  Errors preserve the output. This function requires no I/O.
 * \param[in]       message: Logical fields and borrowed byte spans.
 * \param[out]      size: Complete packet size, including CRC.
 * \return          OK, INVALID, UNSUPPORTED or NO_SPACE.
 */
xlink_status_t xlink_wire_measure(const xlink_msg_t* message, size_t* size);

/**
 * \brief           Encode an entire packet including its end-to-end CRC32C
 * \details         Output is caller-owned. Capacity and result use bytes.
 *                  Buffers must be disjoint or already at their final offsets.
 *                  A rejected call preserves output bytes and length.
 * \param[in]       message: Fields and spans to encode.
 * \param[out]      output: Destination storage.
 * \param[in]       capacity: Writable bytes in output.
 * \param[out]      written: Actual complete packet length in bytes.
 * \return          OK, INVALID, UNSUPPORTED or NO_SPACE.
 */
xlink_status_t xlink_wire_encode(const xlink_msg_t* message, uint8_t* output,
                                 size_t capacity, size_t* written);

/**
 * \brief           Validate exactly one complete packet, including its CRC
 * \details         On success the returned view borrows the input until it is
 *                  overwritten or released. Failure preserves the prior view.
 * \param[in]       input: One encoded packet.
 * \param[in]       length: Exact number of bytes in input.
 * \param[out]      message: Validated field and span view.
 * \return          OK, INVALID, CORRUPT or UNSUPPORTED.
 */
xlink_status_t xlink_wire_decode(const uint8_t* input, size_t length,
                                 xlink_msg_t* message);

/**
 * \brief           Compute CRC-32C over an arbitrary byte span
 * \details         Supply a readable span or a null pointer with zero length.
 *                  This function leaves all bytes intact.
 * \param[in]       bytes: Data to checksum.
 * \param[in]       count: Span length in bytes.
 * \return          Reflected CRC-32C with initial/final XOR of UINT32_MAX.
 */
uint32_t xlink_crc32c(const uint8_t* bytes, size_t count);

/**
 * \brief           Write one complete request-reference TLV to eight bytes
 * \param[out]      output: Writable space for XLINK_REFERENCE_SIZE bytes.
 * \param[in]       session: Original requester's runtime session.
 * \param[in]       sequence: Original request sequence.
 */
void xlink_wire_reference(uint8_t output[XLINK_REFERENCE_SIZE],
                          uint32_t session, uint16_t sequence);

/**
 * \brief           Read the unique response or ACK reference from its TLVs
 * \details         Inputs are borrowed for the call. Only success updates the
 *                  outputs. A valid kind without references returns NOT_FOUND.
 * \param[in]       message: Sealed or plaintext message with valid TLVs.
 * \param[out]      session: Original requester's session.
 * \param[out]      sequence: Original request sequence.
 * \return          OK, INVALID, UNSUPPORTED or NOT_FOUND.
 */
xlink_status_t xlink_wire_get_reference(const xlink_msg_t* message,
                                        uint32_t* session, uint16_t* sequence);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_WIRE_H */
