/**
 * \file            announcer.c
 * \brief           Bounded publication of presence and device capability events
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/services.h>

#if XLINK_HAS_DISCOVERY && XLINK_HAS_PUBSUB
static uint32_t remaining(bool sent, uint32_t interval, uint32_t last,
                          uint32_t now) {
    uint32_t elapsed = now - last;
    return sent && elapsed < interval ? interval - elapsed : 0U;
}

xlink_status_t xlink_announcer_poll(xlink_announcer_t* p, uint32_t now_ms,
                                    uint32_t* delay_ms) {
    if (p == NULL || p->messenger == NULL || p->info == NULL ||
        p->health == NULL || p->destination == 0U || p->announce_ms == 0U ||
        p->announce_ms > INT32_MAX || p->info->heartbeat_ms == 0U ||
        p->info->heartbeat_ms > INT32_MAX / 3U || delay_ms == NULL) {
        return XLINK_INVALID;
    }
    uint32_t announce =
        remaining(p->announced, p->announce_ms, p->last_announce_ms, now_ms);
    uint32_t heartbeat = remaining(p->heartbeat_sent, p->info->heartbeat_ms,
                                   p->last_heartbeat_ms, now_ms);
    if (announce == 0U || heartbeat == 0U) {
        uint8_t data[XLINK_INFO_SIZE];
        bool send_announce =
            announce == 0U && (heartbeat != 0U || !p->last_was_announce);
        uint16_t port =
            send_announce ? XLINK_PORT_ANNOUNCE : XLINK_PORT_HEARTBEAT;
        size_t size = send_announce ? XLINK_INFO_SIZE : XLINK_HEARTBEAT_SIZE;
        xlink_status_t err =
            send_announce
                ? xlink_info_encode(p->info, data, sizeof(data))
                : xlink_heartbeat_encode(p->health, data, sizeof(data));
        if (err != XLINK_OK) {
            return err;
        }
        xlink_send_options_t policy = XLINK_SEND_OPTIONS_INIT;
        policy.priority = 5;
        err = xlink_publish(p->messenger, p->destination, port, data, size,
                            p->options != NULL ? p->options : &policy, now_ms,
                            NULL);
        if (err != XLINK_OK) {
            return err;
        }
        p->last_was_announce = send_announce;
        if (send_announce) {
            p->announced = true;
            p->last_announce_ms = now_ms;
            announce = p->announce_ms;
        } else {
            p->heartbeat_sent = true;
            p->last_heartbeat_ms = now_ms;
            heartbeat = p->info->heartbeat_ms;
        }
    }
    *delay_ms = announce < heartbeat ? announce : heartbeat;
    return XLINK_OK;
}
#endif
