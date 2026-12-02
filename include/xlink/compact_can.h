/**
 * \file            compact_can.h
 * \brief           Static single-hop Classic CAN channels with full Wire CRC32C
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_COMPACT_CAN_H
#define XLINK_COMPACT_CAN_H

#include "xlink/bindings.h"
#include "xlink/config.h"

#if XLINK_HAS_COMPACT_CAN
#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Canonical bytes per peer-provisioned channel template. */
#define XLINK_COMPACT_CAN_DESCRIPTOR_SIZE 18U
/** \brief           Application bytes per self-contained Classic CAN frame. */
#define XLINK_COMPACT_CAN_MAX_PAYLOAD 4U

/** \brief           One fixed unicast DATA or EVENT flow on a trusted bus. */
typedef struct {
    uint32_t session;
    uint16_t source;
    uint16_t destination;
    uint16_t port;
    uint16_t source_station;
    uint16_t destination_station;
    uint8_t priority;
    uint8_t type;
} xlink_compact_can_flow_t;

/** \brief           Caller-owned per-bus binding with an immutable flow table.
 */
typedef struct {
    const xlink_compact_can_flow_t* flows;
    size_t count;
    uint16_t local_station;
    xlink_can_write_fn write;
    void* context;
} xlink_compact_can_t;

/**
 * \brief           Serialize a validated channel for peer provisioning.
 * \param[in]       flow: Static endpoint and link mapping.
 * \param[out]      output: Storage for one complete descriptor.
 * \return          OK or INVALID. Failure preserves output.
 */
xlink_status_t
xlink_compact_can_describe(const xlink_compact_can_flow_t* flow,
                           uint8_t output[XLINK_COMPACT_CAN_DESCRIPTOR_SIZE]);

/**
 * \brief           Bind one station to its verified flow templates.
 * \details         Each bus admits one compact flow per priority.
 *                  Stop and drain both ends before changing templates.
 *                  Failure preserves the previous binding.
 * \param[out]      binding: Per-interface state to initialize.
 * \param[in]       local_station: Local participant in 1..1022.
 * \param[in]       flows: Immutable table borrowed for binding lifetime.
 * \param[in]       count: Number of flows, 1..8.
 * \param[in]       peer_descriptors: Trusted peer data in flow order.
 * \param[in]       descriptors_size: Exact peer descriptor bytes.
 * \param[in]       write: Whole-frame driver, or NULL for receive-only.
 * \param[in]       context: Driver state borrowed for binding lifetime.
 * \return          OK, INVALID, or DENIED for differing peer descriptors.
 */
xlink_status_t
xlink_compact_can_init(xlink_compact_can_t* binding, uint16_t local_station,
                       const xlink_compact_can_flow_t* flows, size_t count,
                       const uint8_t* peer_descriptors, size_t descriptors_size,
                       xlink_can_write_fn write, void* context);

/**
 * \brief           Detect the reserved compact namespace.
 * \param[in]       identifier: Raw 29-bit EFF ID without driver flags.
 * \return          True for a compact ID. Filter EFF data frames first.
 */
bool xlink_compact_can_identifier(uint32_t identifier);

/**
 * \brief           Submit one verified Wire packet to the CAN driver.
 * \param[in]       adapter: Initialized physical CAN interface binding.
 * \param[in]       next_hop: Configured destination station.
 * \param[in]       packet: Complete borrowed Wire v1 packet.
 * \param[in]       size: Exact packet length in bytes.
 * \param[in]       priority: Priority matching the Wire field.
 * \return          OK on acceptance, BUSY to retry the entire packet,
 *                  NO_SPACE above four bytes of application data,
 *                  NOT_FOUND for a missing route or template,
 *                  UNSUPPORTED for ineligible semantics, or driver error.
 */
xlink_status_t xlink_compact_can_send(void* adapter, uint32_t next_hop,
                                      const uint8_t* packet, size_t size,
                                      uint8_t priority);

/**
 * \brief           Recover a Wire packet and verify its original CRC.
 * \param[in]       binding: Initialized receiving interface.
 * \param[in]       frame: Classic CAN extended-ID data frame.
 * \param[in]       receive: Consumes or copies packet during callback.
 * \param[in]       context: Receiver state borrowed during callback.
 * \return          Callback result, NOT_FOUND for unrelated traffic,
 *                  CORRUPT for invalid DLC or CRC, or INVALID for
 *                  bad inputs. Retain the entire frame to retry BUSY.
 */
xlink_status_t xlink_compact_can_input(const xlink_compact_can_t* binding,
                                       const xlink_can_frame_t* frame,
                                       xlink_link_receive_fn receive,
                                       void* context);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_HAS_COMPACT_CAN */
#endif /* XLINK_COMPACT_CAN_H */
