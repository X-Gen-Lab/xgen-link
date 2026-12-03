/**
 * \file            transport_socketcan.h
 * \brief           Nonblocking Linux CAN_RAW descriptor adapter
 * \author          X-Gen Lab
 */
#ifndef XLINK_TRANSPORT_SOCKETCAN_H
#define XLINK_TRANSPORT_SOCKETCAN_H

#include <xlink/transport_tx.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Submit one extended data frame through a borrowed int descriptor.
 * COPIED confirms kernel acceptance; physical completion is owned by the
 * controller. BUSY consumes no frame. The owner opens, configures, polls
 * and closes the descriptor after quiescing the transport. */
xlink_transport_offer_t
xlink_transport_socketcan_offer(void* descriptor,
                                const xlink_transport_frame_t* frame,
                                xlink_transport_ticket_t ticket);

/** \brief Read one complete Linux CAN or CAN FD data frame without blocking.
 * Supply a 64-byte data area, valid until its last consumer releases it.
 * An empty queue gives BUSY. Unrelated frames return NOT_FOUND after consuming
 * one datagram. Failure preserves frame and data. */
xlink_status_t
xlink_transport_socketcan_read(int descriptor,
                               uint8_t data[XLINK_TRANSPORT_FD_MTU],
                               xlink_transport_frame_t* frame);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_TRANSPORT_SOCKETCAN_H */
