/**
 * \file            transport_frame.h
 * \brief           Single-hop CAN frame geometry and mapping isolation
 * \author          X-Gen Lab
 */
#ifndef XLINK_TRANSPORT_FRAME_H
#define XLINK_TRANSPORT_FRAME_H

#include <stdbool.h>
#include <stdint.h>
#include <xlink/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Capabilities required by a deployment. Clear representations need
 * explicit trust in the publisher, link and mapping at both endpoints. */
typedef enum {
    XLINK_TRANSPORT_TRUSTED_LINK = 1U,
    XLINK_TRANSPORT_REQUIRE_AUTH = 2U,
    XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK = 4U
} xlink_transport_policy_t;

/** \brief Fixed representation selected by the registered extended CAN ID. */
typedef enum {
    XLINK_TRANSPORT_SEGMENT_CLASSIC = 0,
    XLINK_TRANSPORT_SEGMENT_FD = 1,
    XLINK_TRANSPORT_COMPACT = 2
} xlink_transport_mode_t;

/** \brief Properties reported by the driver for a CAN frame. */
typedef enum {
    XLINK_TRANSPORT_EXTENDED = 1U,
    XLINK_TRANSPORT_FD = 2U,
    XLINK_TRANSPORT_RTR = 4U,
    XLINK_TRANSPORT_ERROR = 8U
} xlink_transport_frame_flag_t;

/** \brief Classic CAN data-area capacity in bytes. */
#define XLINK_TRANSPORT_CLASSIC_MTU 8U
/** \brief CAN FD data-area capacity in bytes. */
#define XLINK_TRANSPORT_FD_MTU 64U
/** \brief Number of bytes preceding segment data. */
#define XLINK_TRANSPORT_SEGMENT_HEADER 4U

/** \brief Boundary bits in the first segment header octet. */
typedef enum {
    XLINK_TRANSPORT_FIRST = 1U,
    XLINK_TRANSPORT_LAST = 2U
} xlink_transport_segment_flag_t;

/** \brief Normalized driver data frame. Size counts actual data-area bytes,
 * including any CAN FD padding. The driver maps hardware DLC to this size.
 */
typedef struct {
    uint32_t can_id;
    const uint8_t* data;
    uint8_t size;
    uint8_t flags;
} xlink_transport_frame_t;

/** \brief Validated slice of a single-hop record. Data borrows the frame. */
typedef struct {
    const uint8_t* data;
    uint16_t total;
    uint16_t offset;
    uint8_t size;
    uint8_t transfer_id;
    bool first;
    bool last;
} xlink_transport_segment_t;

/** \brief Product evidence covering both ends and all retained old frames.
 * last_release_us is a monotonic timestamp after the last possible old
 * release, including driver and bridge queues.
 */
typedef struct {
    uint64_t last_release_us;
    bool both_closed;
    bool queues_drained;
    bool mapping_confirmed;
} xlink_transport_barrier_t;

/** \brief Return the mode's frame capacity in bytes, or zero for an unknown
 * mode. Compact always uses a Classic data frame.
 */
uint8_t xlink_transport_mtu(uint8_t mode);

/** \brief Check extended data-frame format, identifier and legal wire size
 * for the selected 8- or 64-byte MTU.
 */
bool xlink_transport_frame_valid(const xlink_transport_frame_t* frame,
                                 uint8_t mtu);

/** \brief Encode one canonical segment into disjoint output storage. On
 * success, size includes DLC padding and next is the next record offset.
 * Record size is 1..65535 bytes. Offset must fall on a segment boundary.
 */
xlink_status_t xlink_transport_segment_encode(uint8_t mtu, uint8_t transfer_id,
                                              const uint8_t* record,
                                              uint16_t total, uint16_t offset,
                                              uint8_t* out, uint8_t capacity,
                                              uint8_t* size, uint16_t* next);

/** \brief Validate one complete segment, including flags, boundary, DLC and
 * zero padding. A first frame declares its own total. A continuation requires
 * the total of its matching live transfer. Failure leaves segment intact.
 */
xlink_status_t
xlink_transport_segment_decode(uint8_t mtu, const uint8_t* data, uint8_t size,
                               uint16_t active_total,
                               xlink_transport_segment_t* segment);

/** \brief Check the bilateral isolation evidence at local monotonic now_us.
 * Equality with the end of the proven residence interval is sufficient.
 */
bool xlink_transport_barrier_ready(const xlink_transport_barrier_t* barrier,
                                   uint64_t now_us, uint32_t residence_us);

#ifdef __cplusplus
}
#endif

#endif
