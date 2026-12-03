/**
 * \file            stream.c
 * \brief           Bounded byte-stream framing and RS-485 direction control
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings.h>

#include "link_crc.h"
#include <string.h>

size_t xlink_stream_bound(xlink_stream_kind_t kind, size_t mtu) {
    if (mtu == 0U || mtu > UINT16_MAX || mtu > SIZE_MAX - 2U) {
        return 0U;
    }
    size_t raw = mtu + 2U;
    if (kind == XLINK_STREAM_LENGTH) {
        return raw;
    }
    size_t extra = raw / 254U + 2U;
    if (kind != XLINK_STREAM_COBS || raw > SIZE_MAX - extra) {
        return 0U;
    }
    return raw + extra;
}

xlink_status_t xlink_stream_init(xlink_stream_rx_t* rx,
                                 xlink_stream_kind_t kind, uint8_t* storage,
                                 size_t capacity, size_t mtu) {
    size_t bound = xlink_stream_bound(kind, mtu);
    if (rx == NULL || storage == NULL || bound == 0U) {
        return XLINK_INVALID;
    }
    size_t needed = kind == XLINK_STREAM_COBS ? bound - 1U : mtu;
    if (capacity < needed) {
        return XLINK_NO_SPACE;
    }
    *rx = (xlink_stream_rx_t){
        .storage = storage, .capacity = needed, .mtu = mtu, .kind = kind};
    return XLINK_OK;
}

static size_t cobs_encode(const uint8_t* packet, size_t size, uint8_t* out) {
    uint16_t crc = link_crc16(packet, size);
    uint8_t trailers[2] = {(uint8_t)crc, (uint8_t)(crc >> 8U)};
    size_t code_at = 0U;
    size_t pos = 1U;
    uint8_t code = 1U;
    for (size_t i = 0; i < size + 2U; ++i) {
        uint8_t value = i < size ? packet[i] : trailers[i - size];
        if (value != 0U) {
            out[pos++] = value;
            ++code;
        }
        if (value == 0U || code == UINT8_MAX) {
            out[code_at] = code;
            code_at = pos++;
            code = 1U;
        }
    }
    out[code_at] = code;
    out[pos++] = 0U;
    return pos;
}

xlink_status_t xlink_stream_encode(xlink_stream_kind_t kind,
                                   const uint8_t* packet, size_t size,
                                   uint8_t* out, size_t capacity,
                                   size_t* written) {
    size_t bound = xlink_stream_bound(kind, size);
    if (packet == NULL || out == NULL || written == NULL || bound == 0U) {
        return XLINK_INVALID;
    }
    if (capacity < bound) {
        return XLINK_NO_SPACE;
    }
    if (kind == XLINK_STREAM_COBS) {
        *written = cobs_encode(packet, size, out);
    } else {
        out[0] = (uint8_t)size;
        out[1] = (uint8_t)(size >> 8U);
        memcpy(out + 2U, packet, size);
        *written = size + 2U;
    }
    return XLINK_OK;
}

static xlink_status_t cobs_finish(xlink_stream_rx_t* rx, size_t encoded) {
    size_t read_at = 0U;
    size_t write_at = 0U;
    while (read_at < encoded) {
        uint8_t code = rx->storage[read_at++];
        size_t run = (size_t)code - 1U;
        if (code == 0U || run > encoded - read_at) {
            return XLINK_CORRUPT;
        }
        memmove(rx->storage + write_at, rx->storage + read_at, run);
        write_at += run;
        read_at += run;
        if (code != UINT8_MAX && read_at < encoded) {
            rx->storage[write_at++] = 0U;
        }
    }
    if (write_at < 3U || write_at - 2U > rx->mtu) {
        return XLINK_CORRUPT;
    }
    size_t size = write_at - 2U;
    uint16_t crc = link_crc16(rx->storage, size);
    if (rx->storage[size] != (uint8_t)crc ||
        rx->storage[size + 1U] != (uint8_t)(crc >> 8U)) {
        return XLINK_CORRUPT;
    }
    rx->ready = size;
    return XLINK_OK;
}

static xlink_status_t cobs_push(xlink_stream_rx_t* rx, uint8_t byte) {
    if (byte != 0U) {
        if (rx->count == rx->capacity) {
            rx->discard = true;
        } else if (!rx->discard) {
            rx->storage[rx->count++] = byte;
        }
        return XLINK_OK;
    }
    size_t count = rx->count;
    rx->count = 0U;
    if (rx->discard) {
        rx->discard = false;
        return XLINK_NO_SPACE;
    }
    return count == 0U ? XLINK_OK : cobs_finish(rx, count);
}

static xlink_status_t length_push(xlink_stream_rx_t* rx, uint8_t byte) {
    if (rx->expected == 0U) {
        if (rx->prefix_count == 0U) {
            rx->prefix = byte;
            rx->prefix_count = 1U;
            return XLINK_OK;
        }
        rx->prefix_count = 0U;
        rx->expected = (size_t)(rx->prefix | ((uint16_t)byte << 8U));
        if (rx->expected == 0U || rx->expected > rx->mtu) {
            /* A length-prefixed stream has no synchronization delimiter. */
            rx->discard = true;
            return XLINK_CORRUPT;
        }
        return XLINK_OK;
    }
    rx->storage[rx->count++] = byte;
    if (rx->count == rx->expected) {
        rx->ready = rx->count;
        rx->count = 0U;
        rx->expected = 0U;
    }
    return XLINK_OK;
}

static xlink_status_t stream_deliver(xlink_stream_rx_t* rx,
                                     xlink_link_receive_fn receive,
                                     void* context) {
    if (rx->ready == 0U) {
        return XLINK_OK;
    }
    xlink_status_t status =
        receive(context, rx->ready_neighbor, rx->storage, rx->ready);
    if (status != XLINK_BUSY) {
        rx->ready = 0U;
    }
    return status;
}

xlink_status_t xlink_stream_feed(xlink_stream_rx_t* rx, uint32_t neighbor,
                                 const uint8_t* bytes, size_t size,
                                 size_t* consumed,
                                 xlink_link_receive_fn receive, void* context) {
    if (rx == NULL || consumed == NULL || receive == NULL ||
        (bytes == NULL && size != 0U)) {
        return XLINK_INVALID;
    }
    *consumed = 0U;
    if (rx->kind == XLINK_STREAM_LENGTH && rx->discard) {
        return XLINK_CORRUPT;
    }
    xlink_status_t status = stream_deliver(rx, receive, context);
    while (status == XLINK_OK && *consumed < size) {
        uint8_t byte = bytes[(*consumed)++];
        status = rx->kind == XLINK_STREAM_COBS ? cobs_push(rx, byte)
                                               : length_push(rx, byte);
        if (status == XLINK_OK && rx->ready != 0U) {
            rx->ready_neighbor = neighbor;
            status = stream_deliver(rx, receive, context);
        }
    }
    return status;
}

enum { RS_IDLE, RS_QUEUED, RS_SETUP, RS_DRAIN, RS_GUARD };

xlink_status_t xlink_rs485_init(xlink_rs485_t* port,
                                const xlink_rs485_ops_t* ops, void* context,
                                uint8_t* storage, size_t capacity,
                                uint32_t setup_us, uint32_t turnaround_us) {
    if (port == NULL || ops == NULL || ops->set_transmit == NULL ||
        ops->start == NULL || ops->line_idle == NULL || storage == NULL ||
        capacity < xlink_stream_bound(XLINK_STREAM_COBS, 1U) ||
        setup_us >= UINT32_C(0x80000000) ||
        turnaround_us >= UINT32_C(0x80000000)) {
        return XLINK_INVALID;
    }
    *port = (xlink_rs485_t){.ops = ops,
                            .context = context,
                            .storage = storage,
                            .capacity = capacity,
                            .setup_us = setup_us,
                            .turnaround_us = turnaround_us};
    return XLINK_OK;
}

xlink_status_t xlink_rs485_send(void* adapter, uint32_t next_hop,
                                const uint8_t* packet, size_t size,
                                uint8_t priority) {
    xlink_rs485_t* port = adapter;
    (void)next_hop;
    if (port == NULL || packet == NULL || size == 0U || priority > 7U) {
        return XLINK_INVALID;
    }
    if (port->state != RS_IDLE) {
        return XLINK_BUSY;
    }
    xlink_status_t status =
        xlink_stream_encode(XLINK_STREAM_COBS, packet, size, port->storage,
                            port->capacity, &port->size);
    if (status == XLINK_OK) {
        port->state = RS_QUEUED;
    }
    return status;
}

xlink_status_t xlink_rs485_poll(xlink_rs485_t* port, uint32_t now_us,
                                bool grant) {
    if (port == NULL) {
        return XLINK_INVALID;
    }
    switch (port->state) {
        case RS_QUEUED:
            if (grant) {
                port->ops->set_transmit(port->context, true);
                port->since = now_us;
                port->state = RS_SETUP;
            }
            break;
        case RS_SETUP:
            if (now_us - port->since >= port->setup_us) {
                xlink_status_t status =
                    port->ops->start(port->context, port->storage, port->size);
                if (status == XLINK_OK) {
                    port->state = RS_DRAIN;
                } else {
                    /* A rejected start never borrowed the buffer or drove bits.
                     * Relinquish the bus so a busy driver cannot starve peers.
                     */
                    port->ops->set_transmit(port->context, false);
                    port->state = status == XLINK_BUSY ? RS_QUEUED : RS_IDLE;
                }
                return status;
            }
            break;
        case RS_DRAIN:
            if (port->ops->line_idle(port->context)) {
                port->ops->set_transmit(port->context, false);
                port->since = now_us;
                port->state = RS_GUARD;
            }
            break;
        case RS_GUARD:
            if (now_us - port->since >= port->turnaround_us) {
                port->state = RS_IDLE;
            }
            break;
        default:
            break;
    }
    return XLINK_OK;
}

bool xlink_rs485_pending(const xlink_rs485_t* port) {
    return port != NULL && port->state != RS_IDLE;
}
