/**
 * \file            segments_internal.h
 * \brief           Shared single-hop segmentation for CAN and record media
 * \author          X-Gen Lab
 */
#ifndef XLINK_SEGMENTS_INTERNAL_H
#define XLINK_SEGMENTS_INTERNAL_H

#include <xlink/bindings.h>

#define XLINK_SEGMENT_HEADER 3U
#define XLINK_TRANSFER_MASK  0x3fU

size_t xlink_segment_write(uint8_t* frame, uint16_t frame_mtu,
                           uint8_t transfer_id, const uint8_t* packet,
                           uint16_t total, uint16_t offset);
size_t xlink_segment_dlc_size(size_t required);
xlink_status_t xlink_segment_input(xlink_reassembly_t* rx, uint32_t now_ms,
                                   uint32_t key, uint32_t neighbor,
                                   const uint8_t* data, size_t size,
                                   bool padded_dlc,
                                   xlink_link_receive_fn receive,
                                   void* context);

#endif /* XLINK_SEGMENTS_INTERNAL_H */
