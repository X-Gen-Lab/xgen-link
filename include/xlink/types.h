/**
 * \file            types.h
 * \brief           Shared packet fields and admission results
 * \author          X-Gen Lab
 */
#ifndef XLINK_TYPES_H
#define XLINK_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xlink/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Network packet kinds shared by local and remote delivery.
 */
typedef enum {
    XLINK_DATA = 1,
    XLINK_REQUEST,
    XLINK_RESPONSE,
    XLINK_EVENT,
    XLINK_STREAM,
    XLINK_ACK
} xlink_kind_t;

#define XLINK_F_RELIABLE    0x08U
#define XLINK_F_SECURE      0x10U
#define XLINK_EXT_REFERENCE 0x81U
#define XLINK_EXT_SECURITY  0x82U
#define XLINK_UNICAST_MAX   UINT16_C(0x7fff)
#define XLINK_GROUP_MIN     UINT16_C(0x8000)
#define XLINK_BROADCAST     UINT16_C(0xffff)

/**
 * \brief           Synchronously borrowed protocol message, lengths in bytes
 * \details         Source and destination are network-local node identifiers.
 *                  A reference to payload or extensions expires at return of
 *                  the receiving call unless the caller explicitly owns it.
 */
typedef struct {
    uint32_t session;
    uint16_t source;
    uint16_t destination;
    uint16_t port;
    uint16_t sequence;
    uint16_t payload_len;
    uint8_t type;
    uint8_t priority;
    uint8_t hops;
    uint8_t flags;
    uint8_t extensions_len;
    const uint8_t* extensions;
    const uint8_t* payload;
} xlink_msg_t;

#ifdef __cplusplus
}
#endif
#endif /* XLINK_TYPES_H */
