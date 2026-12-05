/**
 * \file            uart.c
 * \brief           Checked SLIP framing with CRC32C and stream recovery
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/uart/uart.h>

#include "../../codec/bytes.h"
#include "../../codec/crc32c.h"
#include "../../transport/record_internal.h"

enum { END = 0xc0, ESC = 0xdb, ESC_END = 0xdc, ESC_ESC = 0xdd, CRC_BYTES = 4 };

xlink_status_t xlink_uart_capacity(uint16_t max_record, size_t* capacity) {
    if (!max_record || !capacity) {
        return XLINK_INVALID;
    }
    uint32_t worst = ((uint32_t)max_record + CRC_BYTES) * 2U + 1U;
    if (worst != (size_t)worst) {
        return XLINK_NO_SPACE;
    }
    *capacity = (size_t)worst;
    return XLINK_OK;
}

static bool needs_escape(uint8_t byte) {
    return byte == END || byte == ESC;
}

static uint32_t escaped_size(const uint8_t* input, uint16_t size) {
    uint32_t width = size;
    for (uint16_t i = 0; i < size; ++i) {
        width += needs_escape(input[i]);
    }
    return width;
}

static uint8_t* escape(uint8_t* output, const uint8_t* input, uint16_t size) {
    for (uint16_t i = 0; i < size; ++i) {
        uint8_t byte = input[i];
        if (needs_escape(byte)) {
            *output++ = ESC;
            byte = byte == END ? ESC_END : ESC_ESC;
        }
        *output++ = byte;
    }
    return output;
}

xlink_status_t xlink_uart_encode(const uint8_t* data, uint16_t size,
                                 uint8_t* output, size_t capacity,
                                 size_t* written) {
    if (!data || !size || !output || !written) {
        return XLINK_INVALID;
    }
    uint8_t crc[CRC_BYTES];
    xlink_put32(crc, xlink_crc32c_value(data, size));
    uint32_t required =
        escaped_size(data, size) + escaped_size(crc, CRC_BYTES) + 1U;
    if (required > capacity) {
        return XLINK_NO_SPACE;
    }
    uint8_t* tail = escape(escape(output, data, size), crc, CRC_BYTES);
    *tail = END;
    *written = (size_t)required;
    return XLINK_OK;
}

xlink_status_t xlink_uart_rx_init(xlink_uart_rx_t* rx,
                                  const xlink_uart_rx_config_t* config) {
    if (!rx || !config || !config->storage || !config->max_record ||
        !config->residence_us || !config->accept) {
        return XLINK_INVALID;
    }
    if (rx->config) {
        return XLINK_BUSY;
    }
    if ((uint32_t)config->max_record + CRC_BYTES > config->capacity) {
        return XLINK_NO_SPACE;
    }
    *rx = (xlink_uart_rx_t){.config = config};
    return XLINK_OK;
}

static xlink_status_t deliver(xlink_uart_rx_t* rx) {
    if (rx->now_us >= rx->deadline_us) {
        rx->ready = 0;
        return XLINK_TIMEOUT;
    }
    const xlink_record_t record = {.data = rx->config->storage,
                                   .size = rx->ready,
                                   .first_us = rx->first_us,
                                   .deadline_us = rx->deadline_us};
    rx->calling = true;
    xlink_status_t status = rx->config->accept(rx->config->context, &record);
    rx->calling = false;
    if (status != XLINK_BUSY) {
        rx->ready = 0;
    }
    return status;
}

static xlink_status_t finish(xlink_uart_rx_t* rx) {
    size_t used = rx->used;
    bool escaped = rx->escaped;
    rx->used = 0;
    rx->escaped = false;
    const uint8_t* data = rx->config->storage;
    if (escaped || used <= CRC_BYTES ||
        xlink_crc32c_value(data, used - CRC_BYTES) !=
            xlink_get32(data + used - CRC_BYTES)) {
        return XLINK_CORRUPT;
    }
    rx->ready = (uint16_t)(used - CRC_BYTES);
    return deliver(rx);
}

static xlink_status_t drop(xlink_uart_rx_t* rx, xlink_status_t reason) {
    rx->used = 0;
    rx->escaped = false;
    rx->dropping = true;
    return reason;
}

xlink_status_t xlink_uart_rx_feed(xlink_uart_rx_t* rx, const uint8_t* data,
                                  size_t size, uint64_t observed_us,
                                  uint64_t now_us, size_t* consumed) {
    if (!rx || !rx->config || (!data && size) || !consumed ||
        observed_us > now_us || now_us < rx->now_us) {
        return XLINK_INVALID;
    }
    *consumed = 0;
    if (rx->calling) {
        return XLINK_BUSY;
    }
    rx->now_us = now_us;
    if (rx->ready) {
        return deliver(rx);
    }
    if ((rx->used || rx->escaped) && now_us >= rx->deadline_us) {
        return drop(rx, XLINK_TIMEOUT);
    }

    const size_t limit = (size_t)rx->config->max_record + CRC_BYTES;
    while (*consumed < size) {
        uint8_t byte = data[(*consumed)++];
        if (rx->dropping) {
            rx->dropping = byte != END;
            continue;
        }
        if (byte == END) {
            if (rx->used || rx->escaped) {
                return finish(rx);
            }
            continue;
        }
        if (!rx->used && !rx->escaped) {
            rx->first_us = observed_us;
            rx->deadline_us =
                xlink_record_deadline(observed_us, rx->config->residence_us);
            if (now_us >= rx->deadline_us) {
                return drop(rx, XLINK_TIMEOUT);
            }
        }
        if (rx->escaped) {
            if (byte != ESC_END && byte != ESC_ESC) {
                return drop(rx, XLINK_CORRUPT);
            }
            byte = byte == ESC_END ? END : ESC;
            rx->escaped = false;
        } else if (byte == ESC) {
            rx->escaped = true;
            continue;
        }
        if (rx->used >= limit) {
            return drop(rx, XLINK_NO_SPACE);
        }
        rx->config->storage[rx->used++] = byte;
    }
    return XLINK_OK;
}

xlink_status_t xlink_uart_rx_deinit(xlink_uart_rx_t* rx) {
    if (!rx || !rx->config) {
        return XLINK_INVALID;
    }
    if (rx->calling) {
        return XLINK_BUSY;
    }
    *rx = (xlink_uart_rx_t){0};
    return XLINK_OK;
}

xlink_status_t xlink_uart_tx_init(xlink_uart_tx_t* tx,
                                  const xlink_uart_tx_config_t* config) {
    if (!tx || !config || !config->storage || !config->write) {
        return XLINK_INVALID;
    }
    if (tx->config) {
        return XLINK_BUSY;
    }
    size_t required;
    xlink_status_t status = xlink_uart_capacity(config->max_record, &required);
    if (status != XLINK_OK) {
        return status;
    }
    if (required > config->capacity) {
        return XLINK_NO_SPACE;
    }
    *tx = (xlink_uart_tx_t){.config = config};
    return XLINK_OK;
}

xlink_status_t xlink_uart_tx_submit(void* context, const xlink_record_t* record,
                                    uint64_t now_us) {
    xlink_uart_tx_t* tx = context;
    if (!tx || !tx->config || now_us < tx->now_us) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    tx->now_us = now_us;
    if (xlink_uart_tx_pending(tx)) {
        return XLINK_BUSY;
    }
    xlink_status_t status =
        xlink_record_check(record, tx->config->max_record, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    status = xlink_uart_encode(record->data, record->size, tx->config->storage,
                               tx->config->capacity, &tx->end);
    if (status == XLINK_OK) {
        tx->deadline_us = record->deadline_us;
    }
    return status;
}

static void retire(xlink_uart_tx_t* tx, bool abort) {
    tx->end = 0;
    tx->offset = 0;
    tx->aborting = abort;
}

xlink_status_t xlink_uart_tx_step(xlink_uart_tx_t* tx, uint64_t now_us) {
    static const uint8_t abort[] = {ESC, END};
    if (!tx || !tx->config || now_us < tx->now_us) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    tx->now_us = now_us;
    if (!xlink_uart_tx_pending(tx)) {
        return XLINK_NOT_FOUND;
    }
    if (!tx->aborting && now_us >= tx->deadline_us) {
        retire(tx, tx->offset != 0);
        return XLINK_TIMEOUT;
    }
    const uint8_t* bytes = tx->aborting ? abort : tx->config->storage;
    size_t end = tx->aborting ? sizeof(abort) : tx->end;
    size_t offered = end - tx->offset;
    size_t copied = 0;
    tx->calling = true;
    xlink_status_t status = tx->config->write(
        tx->config->context, bytes + tx->offset, offered, &copied);
    tx->calling = false;
    if (status == XLINK_OK) {
        if (!copied || copied > offered) {
            /* A broken provider may already have handed bytes to the line. */
            retire(tx, true);
            return XLINK_IO;
        }
        tx->offset += copied;
        if (tx->offset == end) {
            retire(tx, false);
        }
    } else if (status != XLINK_BUSY && !tx->aborting) {
        retire(tx, tx->offset != 0);
    }
    return status;
}

xlink_status_t xlink_uart_tx_cancel(xlink_uart_tx_t* tx) {
    if (!tx || !tx->config) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    if (!tx->end) {
        return XLINK_NOT_FOUND;
    }
    retire(tx, tx->offset != 0);
    return XLINK_OK;
}

bool xlink_uart_tx_pending(const xlink_uart_tx_t* tx) {
    return tx && tx->config && (tx->end || tx->aborting);
}

xlink_status_t xlink_uart_tx_deinit(xlink_uart_tx_t* tx) {
    if (!tx || !tx->config) {
        return XLINK_INVALID;
    }
    if (tx->calling || xlink_uart_tx_pending(tx)) {
        return XLINK_BUSY;
    }
    *tx = (xlink_uart_tx_t){0};
    return XLINK_OK;
}

xlink_status_t xlink_uart_tx_discard(xlink_uart_tx_t* tx,
                                     const xlink_uart_isolation_t* proof) {
    if (!tx || !tx->config) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    if (!proof || !proof->old_path_fenced || !proof->peer_rx_reset) {
        return XLINK_DENIED;
    }
    *tx = (xlink_uart_tx_t){0};
    return XLINK_OK;
}
