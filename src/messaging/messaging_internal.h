/**
 * \file            messaging_internal.h
 * \brief           Private delivery records owned by one local node
 * \author          X-Gen Lab
 */
#ifndef XLINK_MESSAGING_INTERNAL_H
#define XLINK_MESSAGING_INTERNAL_H

#include "../codec/bytes.h"
#include <xlink/config.h>
#include <xlink/messaging.h>
#include <xlink/wire.h>

typedef struct {
    uint32_t started;
    uint32_t next_try;
    xlink_completion_fn complete;
    void* context;
    uint16_t destination;
    uint16_t port;
    uint16_t sequence;
    uint16_t length;
    uint8_t type;
    uint8_t priority;
    uint8_t hops;
    uint8_t flags;
    uint8_t attempts;
    bool timestamp;
} xlink_pending_t;

typedef struct {
    uint32_t session;
    uint32_t expires;
    uint32_t next_try;
    uint16_t source;
    uint16_t port;
    uint16_t sequence;
    uint16_t peer_index;
    uint16_t reply_sequence;
    uint16_t reply_length;
    uint8_t type;
    uint8_t priority;
    uint8_t flags;
    uint8_t result;
    bool feedback_pending;
} xlink_history_t;

typedef struct {
    uint32_t session;
    uint16_t id;
    uint16_t max_payload;
    uint16_t max_pending;
    uint16_t retired_sequence;
    bool has_retired;
    bool limited;
} xlink_delivery_peer_t;

typedef struct {
    uint16_t sequence;
    bool used;
} xlink_sample_t;

struct xlink_messenger {
    xlink_messaging_config_t config;
    xlink_pending_t* pending;
    xlink_history_t* history;
    xlink_delivery_peer_t* peers;
    xlink_sample_t* samples;
    uint8_t* retained;
    uint8_t* replies;
    uint32_t next_sequence;
    size_t cursor;
    bool working;
#if XLINK_PROFILE_LEVEL >= 2
    xlink_messaging_stats_t stats;
#endif
};

#if XLINK_PROFILE_LEVEL >= 2
static inline void xlink_count_event(uint32_t* value) {
    if (*value != UINT32_MAX) {
        ++*value;
    }
}

#define XLINK_DELIVERY_COUNT(m, field) xlink_count_event(&(m)->stats.field)
#else
#define XLINK_DELIVERY_COUNT(m, field) ((void)0)
#endif

static inline bool xlink_due(uint32_t now, uint32_t deadline) {
    return (uint32_t)(now - deadline) < UINT32_C(0x80000000);
}

static inline bool xlink_temporary(xlink_status_t status) {
    return status == XLINK_BUSY || status == XLINK_NO_SPACE;
}

/* A free peer slot is not committed until the user or an outstanding
 * transaction accepts the packet. Rejected receives cannot leak slots. */
xlink_status_t xlink_delivery_peer(xlink_messenger_t* messenger, uint16_t peer,
                                   uint32_t session,
                                   xlink_delivery_peer_t** slot);

void xlink_delivery_complete(xlink_messenger_t* messenger,
                             xlink_pending_t* pending, xlink_status_t result,
                             const xlink_msg_t* response);
void xlink_delivery_retire(xlink_messenger_t* messenger,
                           xlink_history_t* history);
xlink_status_t xlink_delivery_feedback(xlink_messenger_t* messenger,
                                       size_t index, uint32_t now_ms);

#endif /* XLINK_MESSAGING_INTERNAL_H */
