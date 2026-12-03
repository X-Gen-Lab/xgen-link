/**
 * \file            wire_internal.h
 * \brief           Shared little-endian access and canonical header encoder
 * \author          X-Gen Lab
 */
#ifndef XLINK_WIRE_INTERNAL_H
#define XLINK_WIRE_INTERNAL_H

#include "xlink/wire.h"

#include "bytes.h"

/* Caller has validated message and reserved header_len bytes. */
void xlink_wire_header(const xlink_msg_t* message, uint8_t hops,
                       uint8_t* output);

#endif /* XLINK_WIRE_INTERNAL_H */
