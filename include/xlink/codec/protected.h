/**
 * \file            protected.h
 * \brief           Protected Canonical envelope geometry
 * \author          X-Gen Lab
 */
#ifndef XLINK_CODEC_PROTECTED_H
#define XLINK_CODEC_PROTECTED_H

#include <xlink/codec/canonical.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Extra bytes for association, counter and a 16-byte AEAD tag. */
#define XLINK_PROTECTED_OVERHEAD 29U
/** \brief Extra bytes for the optional authenticated timestamp TLV. */
#define XLINK_PROTECTED_STAMP_OVERHEAD 14U

/** \brief Envelope scope. D1 also binds the hop count in trailing AAD. */
typedef enum {
    XLINK_PROTECTED_HOP = 0xd1,
    XLINK_PROTECTED_END = 0xd2
} xlink_protected_scope_t;

/** \brief Source timestamp in the association's provisioned clock domain.
 * Epoch zero in an inspected record indicates that no timestamp is present.
 */
typedef struct {
    uint32_t epoch;
    uint64_t reading_us;
} xlink_protected_stamp_t;

/** \brief Borrowed spans of one protected envelope. Inspection only verifies
 * length, structural fields and the outer CRC. Every field is unverified
 * until session authentication. On prepare, text contains the clear payload
 * and inner CRC. On receive, text contains the encrypted form of those bytes.
 * The tag is exactly 16 bytes. hop.size includes the entire protected record.
 */
typedef struct {
    xlink_canonical_hop_t hop;
    xlink_protected_stamp_t stamp;
    const uint8_t* header;
    const uint8_t* aad;
    const uint8_t* text;
    const uint8_t* tag;
    size_t aad_size;
    size_t text_size;
    uint64_t counter;
    uint32_t association;
    uint8_t header_size;
    uint8_t scope;
} xlink_protected_view_t;

/** \brief Inspect an exact protected record, preserving out on failure. The
 * input remains borrowed through its views. Transit may use only the routing
 * geometry. Authentication and replay checks belong to the receiving session.
 */
xlink_status_t xlink_protected_inspect(const uint8_t* wire, size_t size,
                                       xlink_protected_view_t* out);

/** \brief Build a protected envelope for the already reserved counter.
 * Borrow disjoint input, output and view storage. The Canonical input must
 * have a valid inner and outer CRC and no pre-existing timestamp. A supplied
 * timestamp is inserted in TLV order and covered by the new inner CRC.
 * Failure preserves out and view. On success, the caller protects text and
 * writes the tag before finalizing the outer CRC. D1 AAD has an additional
 * trailing byte containing the original hop count.
 */
xlink_status_t xlink_protected_prepare(const uint8_t* plain, size_t plain_size,
                                       uint8_t scope, uint32_t association,
                                       uint64_t counter,
                                       const xlink_protected_stamp_t* stamp,
                                       uint8_t* out, size_t capacity,
                                       xlink_protected_view_t* view);

/** \brief Refresh the envelope's trailing outer CRC. The caller owns and has
 * validated the entire layout. Can also finalize restored clear Canonical
 * after authenticated decryption. Invalid arguments leave bytes unchanged.
 */
xlink_status_t xlink_protected_crc(uint8_t* owned, size_t size);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_CODEC_PROTECTED_H */
