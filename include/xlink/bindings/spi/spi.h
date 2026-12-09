/**
 * \file            spi.h
 * \brief           Bounded record exchange in a fixed SPI cell
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_BINDINGS_SPI_SPI_H
#define XLINK_BINDINGS_SPI_SPI_H

#include <stdbool.h>
#include <stddef.h>
#include <xlink/transport/record.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Compute the exact cell width. Both peers configure the same record
 * limit. The cell carries a two-byte little-endian length, max_record bytes
 * including zero padding and a little-endian CRC32C over the preceding bytes.
 * Length zero is an idle cell. Errors preserve capacity.
 */
xlink_status_t xlink_spi_capacity(uint16_t max_record, size_t* capacity);

/** \brief Private TX and RX cells remain disjoint and live through deinit.
 * Residence starts at the provider's first selected clock on this receiver.
 * The generation is assigned by the product before arming the provider.
 */
typedef struct {
    uint8_t* tx_cell;
    uint8_t* rx_cell;
    size_t capacity;
    uint64_t generation;
    uint32_t residence_us;
    uint16_t max_record;
    xlink_record_accept_fn accept;
    void* context;
} xlink_spi_config_t;

/** \brief Opaque exchange ticket echoed once after peripheral completion. */
typedef struct {
    uint64_t generation;
    uint32_t sequence;
} xlink_spi_ticket_t;

/** \brief Borrowed full-duplex cells. Set up both controller and target
 * before selecting the target. TX is immutable and RX is write-only for the
 * provider until it reports the exact transaction's last access.
 */
typedef struct {
    const uint8_t* tx;
    uint8_t* rx;
    size_t width;
    xlink_spi_ticket_t ticket;
} xlink_spi_exchange_t;

/** \brief Caller-owned binding, zero before first init. One owner serializes
 * all calls. The product owns peripheral, clocking, cache and chip select.
 * Fields are private.
 */
typedef struct {
    const xlink_spi_config_t* config;
    uint64_t generation;
    uint64_t now_us;
    uint64_t begun_us;
    uint64_t tx_deadline_us;
    uint64_t rx_first_us;
    uint64_t rx_deadline_us;
    size_t width;
    uint32_t sequence;
    uint16_t rx_size;
    bool staged;
    bool active;
    bool closing;
    bool calling;
} xlink_spi_t;

/** \brief Initialize a drained SPI endpoint with an unused generation.
 * Reopening the same state requires an increasing generation.
 */
xlink_status_t xlink_spi_init(xlink_spi_t* spi,
                              const xlink_spi_config_t* config);

/** \brief Copy one record into the free TX cell. The source view is disjoint
 * from both cells and may be released on return. BUSY admits no bytes.
 */
xlink_status_t xlink_spi_submit(void* context, const xlink_record_t* record,
                                uint64_t now_us);

/** \brief Borrow a single exchange's buffers. A stale staged TX is retired
 * with TIMEOUT before arming a new exchange. Prior RX backpressure pauses
 * new exchanges. An empty TX cell can receive a peer record.
 */
xlink_status_t xlink_spi_begin(xlink_spi_t* spi, uint64_t now_us,
                               xlink_spi_exchange_t* exchange);

/** \brief Report chip select released and all DMA/IRQ accesses fenced.
 * exchanged is the observed byte count, zero for a physically fenced abort.
 * first_us anchors receive residence at the first selected clock. A short
 * cell is consumed without delivery. A stale ticket releases no buffers.
 * This call stages a complete valid record for a later owner RX step.
 */
xlink_status_t xlink_spi_complete(xlink_spi_t* spi, xlink_spi_ticket_t ticket,
                                  size_t exchanged, uint64_t first_us,
                                  uint64_t now_us);

/** \brief Offer one staged record. BUSY retains the cell and its original
 * arrival/deadline. The callback borrows bytes through its own return.
 */
xlink_status_t xlink_spi_rx_step(xlink_spi_t* spi, uint64_t now_us);

/** \brief Close admission and release cells once no provider borrows them.
 * BUSY retains every cell. Report final access with xlink_spi_complete
 * after draining or physically aborting an outstanding exchange, then retry.
 */
xlink_status_t xlink_spi_deinit(xlink_spi_t* spi);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_SPI_SPI_H */
