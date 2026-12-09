/**
 * \file            paths.c
 * \brief           Connect production bindings to deterministic virtual media
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "paths.h"

#include <string.h>

uint64_t path_clock(void* context) {
    return ((const path_t*)context)->now;
}

static xlink_status_t admit(void* context, const xlink_canonical_record_t* r,
                            uint64_t observed, uint64_t now,
                            uint64_t* expires) {
    (void)observed;
    (void)now;
    path_t* path = context;
    if (r->kind != XLINK_CANONICAL_SAMPLE || r->domain != 1 || r->source != 1 ||
        r->destination != 2 || r->remaining_hops != 0) {
        return XLINK_DENIED;
    }
    /* The virtual producer and adopter share the original expiry. */
    *expires = path->source_expiry;
    return XLINK_OK;
}

static xlink_status_t can_receive(void* context,
                                  const xlink_transport_rx_record_t* view) {
    path_t* path = context;
    if (view->interface_id != 1 || view->generation != 1 ||
        view->lane != &path->link.can.rx_lane) {
        return XLINK_DENIED;
    }
    const xlink_record_t record = {view->data, view->size, view->started_us,
                                   view->deadline_us};
    return xlink_runtime_record_accept(&path->accept, &record);
}

static xlink_status_t can_submit(void* context, const xlink_record_t* record,
                                 uint64_t now) {
    (void)now;
    path_t* path = context;
    const xlink_transport_tx_record_t tx = {.data = record->data,
                                            .size = record->size,
                                            .deadline_us = record->deadline_us,
                                            .ownership = XLINK_TRANSPORT_COPY};
    return xlink_transport_tx_submit(&path->link.can.tx, 0, 1, &tx);
}

static xlink_status_t uart_write(void* context, const uint8_t* bytes,
                                 size_t size, size_t* written) {
    path_t* path = context;
    size_t consumed = 0;
    if (size > 12) {
        size = 12;
    }
    const xlink_status_t status = xlink_uart_rx_feed(
        &path->link.serial.rx, bytes, size, path->now, path->now, &consumed);
    if (!consumed) {
        return status == XLINK_OK ? XLINK_BUSY : status;
    }
    *written = consumed;
    return XLINK_OK;
}

static xlink_status_t udp_write(void* context, const uint8_t* bytes,
                                uint16_t size) {
    datagram_t* queue = context;
    if (queue->pending) {
        return XLINK_BUSY;
    }
    if (size > sizeof(queue->datagram)) {
        return XLINK_NO_SPACE;
    }
    memcpy(queue->datagram, bytes, size);
    queue->pending = size;
    return XLINK_OK;
}

static xlink_status_t udp_read(void* context, uint8_t* bytes, uint16_t capacity,
                               uint16_t* size) {
    datagram_t* queue = context;
    const uint16_t pending = queue->pending;
    queue->pending = 0;
    if (!pending) {
        return XLINK_BUSY;
    }
    if (pending > capacity) {
        return XLINK_NO_SPACE;
    }
    memcpy(bytes, queue->datagram, pending);
    *size = pending;
    return XLINK_OK;
}

static xlink_status_t serial_start(path_t* p) {
    serial_t* s = &p->link.serial;
    s->tx_config = (xlink_uart_tx_config_t){.storage = s->tx_bytes,
                                            .capacity = sizeof(s->tx_bytes),
                                            .max_record = RECORD_BYTES,
                                            .write = uart_write,
                                            .context = p};
    s->rx_config =
        (xlink_uart_rx_config_t){.storage = s->rx_bytes,
                                 .capacity = sizeof(s->rx_bytes),
                                 .max_record = RECORD_BYTES,
                                 .residence_us = 40,
                                 .accept = xlink_runtime_record_accept,
                                 .context = &p->accept};
    p->send.submit = xlink_uart_tx_submit;
    p->send.context = &s->tx;
    const xlink_status_t status = xlink_uart_rx_init(&s->rx, &s->rx_config);
    return status == XLINK_OK ? xlink_uart_tx_init(&s->tx, &s->tx_config)
                              : status;
}

static xlink_status_t start(void* context, uint64_t generation) {
    path_t* p = context;
    if (generation != 1) {
        return XLINK_DENIED;
    }
    p->accept.authorize = admit;
    p->accept.context = p;
    p->send = (xlink_runtime_record_tx_t){.now = path_clock,
                                          .clock_context = p,
                                          .scratch = p->scratch,
                                          .capacity = sizeof(p->scratch),
                                          .residence_us = 40};
    switch (p->medium) {
        case CAN:
            p->send.submit = can_submit;
            p->send.context = p;
            return demo_can_init_raw(&p->link.can, 0x123, 1, &p->now,
                                     XLINK_TRANSPORT_SEGMENT_CLASSIC,
                                     can_receive, p);
        case UART:
            return serial_start(p);
        case UDP: {
            datagram_t* d = &p->link.datagrams;
            d->config =
                (xlink_udp_config_t){.storage = d->rx_bytes,
                                     .capacity = sizeof(d->rx_bytes),
                                     .max_datagram = RECORD_BYTES,
                                     .residence_us = 40,
                                     .read = udp_read,
                                     .write = udp_write,
                                     .io_context = d,
                                     .accept = xlink_runtime_record_accept,
                                     .accept_context = &p->accept};
            p->send.submit = xlink_udp_submit;
            p->send.context = &d->udp;
            return xlink_udp_init(&d->udp, &d->config);
        }
        default:
            return XLINK_INVALID;
    }
}

static xlink_status_t release(void* context) {
    path_t* p = context;
    switch (p->medium) {
        case CAN:
            return demo_can_close(&p->link.can);
        case UART: {
            serial_t* s = &p->link.serial;
            const xlink_status_t status =
                s->tx.config ? xlink_uart_tx_deinit(&s->tx) : XLINK_OK;
            if (status == XLINK_OK && s->rx.config) {
                return xlink_uart_rx_deinit(&s->rx);
            }
            return status;
        }
        case UDP:
            return xlink_udp_deinit(&p->link.datagrams.udp);
        default:
            return XLINK_INVALID;
    }
}

const xlink_system_stage_ops_t path_stage = {.start = start,
                                             .release = release};

bool path_ready(void* context, uint64_t now, xlink_exec_window_t* window) {
    path_t* p = context;
    uint64_t due = now;
    const bool ready =
        p->medium == CAN ? xlink_transport_tx_next(&p->link.can.tx, now, &due)
        : p->medium == UART ? xlink_uart_tx_pending(&p->link.serial.tx)
                            : p->link.datagrams.pending != 0;
    if (ready) {
        *window = (xlink_exec_window_t){.ready_us = due,
                                        .deadline_us = p->source_expiry};
    }
    return ready;
}

xlink_status_t path_run(void* context, uint64_t now) {
    path_t* p = context;
    switch (p->medium) {
        case CAN: {
            size_t work;
            const xlink_status_t status =
                xlink_transport_tx_step(&p->link.can.tx, 1, &work);
            return status == XLINK_OK ? p->link.can.fault : status;
        }
        case UART:
            return xlink_uart_tx_step(&p->link.serial.tx, now);
        case UDP:
            return xlink_udp_rx_step(&p->link.datagrams.udp, now);
        default:
            return XLINK_INVALID;
    }
}
