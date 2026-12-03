/**
 * \file            compact.h
 * \brief           Codec for the fixed eight-byte velocity SAMPLE
 * \author          X-Gen Lab
 */
#ifndef XLINK_CODEC_COMPACT_H
#define XLINK_CODEC_COMPACT_H

#include <stddef.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Static velocity-i16-v1 schema identifier. */
#define XLINK_COMPACT_VELOCITY_I16_SCHEMA 1U
/** \brief Two signed little-endian i16 velocities, in mm/s and mrad/s. */
#define XLINK_COMPACT_PAYLOAD_SIZE 4U
/** \brief The complete u32 sequence and encoded velocity payload. */
#define XLINK_COMPACT_RECORD_SIZE 8U

/** \brief Decoded sequence and four-byte borrowed schema payload. */
typedef struct {
    uint32_t sequence;
    const uint8_t* payload;
} xlink_compact_sample_t;

/** \brief Encode a little-endian sequence and four pre-encoded payload bytes.
 * The input and output spans must be disjoint. The output is untouched on
 * failure. Only the eight defined bytes are written on success. */
xlink_status_t xlink_compact_encode(uint32_t sequence, const uint8_t* payload,
                                    size_t payload_size, uint8_t* out,
                                    size_t capacity);

/** \brief Decode exactly one Compact record. Failure preserves out. Input and
 * out must be disjoint. On success, payload points into wire and expires when
 * its owner releases or overwrites the record. The binding supplies identity,
 * schema, traffic class, authorization and lifetime evidence. */
xlink_status_t xlink_compact_decode(const uint8_t* wire, size_t size,
                                    xlink_compact_sample_t* out);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_CODEC_COMPACT_H */
