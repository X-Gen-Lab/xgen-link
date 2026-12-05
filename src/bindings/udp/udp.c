/**
 * \file            udp.c
 * \brief           Complete-record datagram assembly and backpressure
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/udp/udp.h>

#include "../../transport/record_internal.h"

xlink_status_t xlink_udp_init(xlink_udp_t* udp,
                              const xlink_udp_config_t* config) {
    if (!udp || !config || (!config->read && !config->write) ||
        !config->max_datagram ||
        config->max_datagram > XLINK_UDP_MAX_DATAGRAM ||
        (config->read &&
         (!config->storage || !config->residence_us || !config->accept))) {
        return XLINK_INVALID;
    }
    if (udp->config) {
        return XLINK_BUSY;
    }
    if (config->read && config->capacity < config->max_datagram) {
        return XLINK_NO_SPACE;
    }
    *udp = (xlink_udp_t){.config = config};
    return XLINK_OK;
}

xlink_status_t xlink_udp_submit(void* context, const xlink_record_t* record,
                                uint64_t now_us) {
    xlink_udp_t* udp = context;
    if (!udp || !udp->config || now_us < udp->now_us) {
        return XLINK_INVALID;
    }
    if (udp->calling) {
        return XLINK_BUSY;
    }
    udp->now_us = now_us;
    if (!udp->config->write) {
        return XLINK_UNSUPPORTED;
    }
    xlink_status_t status =
        xlink_record_check(record, udp->config->max_datagram, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    udp->calling = true;
    status =
        udp->config->write(udp->config->io_context, record->data, record->size);
    udp->calling = false;
    return status;
}

static xlink_status_t read_one(xlink_udp_t* udp) {
    const xlink_udp_config_t* config = udp->config;
    uint16_t size = 0;
    uint64_t deadline =
        xlink_record_deadline(udp->now_us, config->residence_us);
    if (udp->now_us >= deadline) {
        return XLINK_TIMEOUT;
    }
    udp->calling = true;
    xlink_status_t status = config->read(config->io_context, config->storage,
                                         config->max_datagram, &size);
    udp->calling = false;
    if (status != XLINK_OK) {
        return status;
    }
    if (!size || size > config->max_datagram) {
        return size ? XLINK_NO_SPACE : XLINK_CORRUPT;
    }
    udp->size = size;
    udp->first_us = udp->now_us;
    udp->deadline_us = deadline;
    return XLINK_OK;
}

xlink_status_t xlink_udp_rx_step(xlink_udp_t* udp, uint64_t now_us) {
    if (!udp || !udp->config || now_us < udp->now_us) {
        return XLINK_INVALID;
    }
    if (udp->calling) {
        return XLINK_BUSY;
    }
    if (!udp->config->read) {
        return XLINK_UNSUPPORTED;
    }
    udp->now_us = now_us;
    if (!udp->size) {
        xlink_status_t status = read_one(udp);
        if (status != XLINK_OK) {
            return status;
        }
    }
    if (now_us >= udp->deadline_us) {
        udp->size = 0;
        return XLINK_TIMEOUT;
    }
    const xlink_record_t record = {.data = udp->config->storage,
                                   .size = udp->size,
                                   .first_us = udp->first_us,
                                   .deadline_us = udp->deadline_us};
    udp->calling = true;
    xlink_status_t status =
        udp->config->accept(udp->config->accept_context, &record);
    udp->calling = false;
    if (status != XLINK_BUSY) {
        udp->size = 0;
    }
    return status;
}

xlink_status_t xlink_udp_deinit(xlink_udp_t* udp) {
    if (!udp || !udp->config) {
        return XLINK_INVALID;
    }
    if (udp->calling) {
        return XLINK_BUSY;
    }
    *udp = (xlink_udp_t){0};
    return XLINK_OK;
}
