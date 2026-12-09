/**
 * \file            spi.c
 * \brief           Fixed-cell SPI framing and fenced buffer borrows
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/bindings/spi/spi.h>

#include "../../codec/bytes.h"
#include "../../codec/crc32c.h"
#include "../../transport/record_internal.h"

enum { PREFIX_BYTES = 2, CRC_BYTES = 4 };

xlink_status_t xlink_spi_capacity(uint16_t max_record, size_t* capacity) {
    if (!max_record || !capacity) {
        return XLINK_INVALID;
    }
    uint32_t limit = (uint32_t)max_record + PREFIX_BYTES + CRC_BYTES;
    if (limit != (size_t)limit) {
        return XLINK_NO_SPACE;
    }
    *capacity = (size_t)limit;
    return XLINK_OK;
}

static void encode(xlink_spi_t* spi, const uint8_t* data, uint16_t length) {
    uint8_t* out = spi->config->tx_cell;
    size_t checked = spi->width - CRC_BYTES;
    size_t end = PREFIX_BYTES + (size_t)length;
    xlink_put16(out, length);
    if (length) {
        memcpy(out + PREFIX_BYTES, data, length);
    }
    memset(out + end, 0, checked - end);
    xlink_put32(out + checked, xlink_crc32c_value(out, checked));
}

xlink_status_t xlink_spi_init(xlink_spi_t* spi,
                              const xlink_spi_config_t* config) {
    if (!spi || !config || !config->tx_cell || !config->rx_cell ||
        config->tx_cell == config->rx_cell || !config->generation ||
        !config->residence_us || !config->accept) {
        return XLINK_INVALID;
    }
    if (spi->config) {
        return XLINK_BUSY;
    }
    if (config->generation <= spi->generation) {
        return XLINK_DENIED;
    }
    size_t width;
    xlink_status_t status = xlink_spi_capacity(config->max_record, &width);
    if (status != XLINK_OK) {
        return status;
    }
    if (config->capacity < width) {
        return XLINK_NO_SPACE;
    }
    *spi = (xlink_spi_t){
        .config = config, .generation = config->generation, .width = width};
    encode(spi, NULL, 0);
    return XLINK_OK;
}

xlink_status_t xlink_spi_submit(void* context, const xlink_record_t* record,
                                uint64_t now_us) {
    xlink_spi_t* spi = context;
    if (!spi || !spi->config || now_us < spi->now_us) {
        return XLINK_INVALID;
    }
    if (spi->closing) {
        return XLINK_CANCELLED;
    }
    if (spi->calling || spi->staged || spi->active) {
        return XLINK_BUSY;
    }
    spi->now_us = now_us;
    xlink_status_t status =
        xlink_record_check(record, spi->config->max_record, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    encode(spi, record->data, record->size);
    spi->staged = true;
    spi->tx_deadline_us = record->deadline_us;
    return XLINK_OK;
}

xlink_status_t xlink_spi_begin(xlink_spi_t* spi, uint64_t now_us,
                               xlink_spi_exchange_t* exchange) {
    if (!spi || !spi->config || !exchange || now_us < spi->now_us) {
        return XLINK_INVALID;
    }
    if (spi->closing) {
        return XLINK_CANCELLED;
    }
    if (spi->calling || spi->active || spi->rx_size) {
        return XLINK_BUSY;
    }
    spi->now_us = now_us;
    if (spi->staged && now_us >= spi->tx_deadline_us) {
        spi->staged = false;
        encode(spi, NULL, 0);
        return XLINK_TIMEOUT;
    }
    if (spi->sequence == UINT32_MAX) {
        return XLINK_EXHAUSTED;
    }
    spi->active = true;
    spi->begun_us = now_us;
    *exchange =
        (xlink_spi_exchange_t){.tx = spi->config->tx_cell,
                               .rx = spi->config->rx_cell,
                               .width = spi->width,
                               .ticket = {spi->generation, ++spi->sequence}};
    return XLINK_OK;
}

static xlink_status_t collect(xlink_spi_t* spi, uint64_t first_us) {
    const uint8_t* data = spi->config->rx_cell;
    uint16_t length = xlink_get16(data);
    size_t checked = spi->width - CRC_BYTES;
    if (length > spi->config->max_record ||
        xlink_get32(data + checked) != xlink_crc32c_value(data, checked)) {
        return XLINK_CORRUPT;
    }
    for (size_t offset = PREFIX_BYTES + (size_t)length; offset < checked;
         ++offset) {
        if (data[offset]) {
            return XLINK_CORRUPT;
        }
    }
    if (!length) {
        return XLINK_OK;
    }
    uint64_t deadline =
        xlink_record_deadline(first_us, spi->config->residence_us);
    if (spi->now_us >= deadline) {
        return XLINK_TIMEOUT;
    }
    spi->rx_size = length;
    spi->rx_first_us = first_us;
    spi->rx_deadline_us = deadline;
    return XLINK_OK;
}

xlink_status_t xlink_spi_complete(xlink_spi_t* spi, xlink_spi_ticket_t ticket,
                                  size_t exchanged, uint64_t first_us,
                                  uint64_t now_us) {
    if (!spi || !spi->config) {
        return XLINK_INVALID;
    }
    if (!spi->active || ticket.generation != spi->generation ||
        ticket.sequence != spi->sequence) {
        return XLINK_DENIED;
    }
    if (now_us < spi->now_us ||
        (exchanged && (first_us < spi->begun_us || first_us > now_us))) {
        return XLINK_INVALID;
    }
    spi->now_us = now_us;
    spi->active = false;
    if (spi->staged) {
        spi->staged = false;
        encode(spi, NULL, 0);
    }
    if (spi->closing || !exchanged) {
        return XLINK_CANCELLED;
    }
    return exchanged == spi->width ? collect(spi, first_us) : XLINK_CORRUPT;
}

xlink_status_t xlink_spi_rx_step(xlink_spi_t* spi, uint64_t now_us) {
    if (!spi || !spi->config || now_us < spi->now_us) {
        return XLINK_INVALID;
    }
    if (spi->calling) {
        return XLINK_BUSY;
    }
    if (spi->closing) {
        return XLINK_CANCELLED;
    }
    spi->now_us = now_us;
    if (!spi->rx_size) {
        return XLINK_NOT_FOUND;
    }
    if (now_us >= spi->rx_deadline_us) {
        spi->rx_size = 0;
        return XLINK_TIMEOUT;
    }
    const xlink_record_t record = {.data = spi->config->rx_cell + PREFIX_BYTES,
                                   .size = spi->rx_size,
                                   .first_us = spi->rx_first_us,
                                   .deadline_us = spi->rx_deadline_us};
    spi->calling = true;
    xlink_status_t status = spi->config->accept(spi->config->context, &record);
    spi->calling = false;
    if (status != XLINK_BUSY) {
        spi->rx_size = 0;
    }
    return status;
}

xlink_status_t xlink_spi_deinit(xlink_spi_t* spi) {
    if (!spi || !spi->config) {
        return XLINK_INVALID;
    }
    if (spi->calling) {
        return XLINK_BUSY;
    }
    if (spi->active) {
        spi->closing = true;
        return XLINK_BUSY;
    }
    *spi = (xlink_spi_t){.generation = spi->generation};
    return XLINK_OK;
}
