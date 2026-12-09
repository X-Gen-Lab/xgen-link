/**
 * \file            uart_dma.h
 * \brief           Provider-owned STM32 UART DMA blocks and explicit fences
 * \author          X-Gen Lab
 */
#ifndef XLINK_PORTS_STM32_UART_DMA_H
#define XLINK_PORTS_STM32_UART_DMA_H

#include <xlink/bindings/uart/uart.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Finite normal-mode DMA operations used by a single owner.
 * start_tx/start_rx borrow the supplied slab only on OK. finish_tx reports OK
 * after DMA last access and UART transmission complete. finish_rx reports OK
 * after DMA last access with the captured byte count and cache visibility.
 * It may advance first_us from the arm time only with a proven lower bound
 * for the first completed octet on the owner's clock.
 * UART or DMA errors can leave the corresponding slab borrowed through fence.
 * fence closes device IRQ delivery, drains callbacks and all accesses, and
 * either drains shifted octets or proves old-path isolation. Operations must
 * be nonblocking. IRQs wake the owner and leave port state to the owner.
 */
typedef struct {
    xlink_status_t (*start_tx)(void* context, const uint8_t* data,
                               uint16_t size);
    xlink_status_t (*finish_tx)(void* context);
    xlink_status_t (*start_rx)(void* context, uint8_t* data, uint16_t size);
    xlink_status_t (*finish_rx)(void* context, uint16_t* size,
                                uint64_t* first_us);
    xlink_status_t (*fence)(void* context);
} xlink_stm32_uart_dma_ops_t;

/** \brief Borrowed static setup. Give each enabled direction dedicated DMA
 * storage and reserve the UART framing parser's separate receive storage.
 * Omit the unused direction via zero capacity and a null slab. The finite
 * RX block requires host flow control, a bounded sender gap or product
 * recovery after a UART overrun. RX first-use time is conservatively anchored
 * at the DMA arm on the owner's monotonic microsecond clock.
 */
typedef struct {
    const xlink_stm32_uart_dma_ops_t* ops;
    void* context;
    uint8_t* tx_data;
    uint16_t tx_capacity;
    uint8_t* rx_data;
    uint16_t rx_capacity;
    const xlink_uart_rx_config_t* receive;
} xlink_stm32_uart_dma_config_t;

/** \brief Caller-owned provider state. Zero-initialize before first init. */
typedef struct {
    const xlink_stm32_uart_dma_config_t* config;
    xlink_uart_rx_t parser;
    uint64_t rx_first_us;
    uint64_t now_us;
    uint16_t rx_size;
    uint16_t rx_offset;
    bool tx_active;
    bool rx_active;
    bool rx_blocked;
    bool calling;
    bool stopping;
    bool faulted;
} xlink_stm32_uart_dma_t;

/** \brief Bind a fenced device with disjoint storage and prepare UART framing.
 * The board makes the slabs accessible to the configured DMA.
 */
xlink_status_t
xlink_stm32_uart_dma_init(xlink_stm32_uart_dma_t* port,
                          const xlink_stm32_uart_dma_config_t* config);

/** \brief xlink_uart_write_fn COPY provider. Accept one slab-sized prefix.
 * Success establishes only a private DMA copy. Failure preserves written.
 */
xlink_status_t xlink_stm32_uart_dma_write(void* context, const uint8_t* data,
                                          size_t size, size_t* written);

/** \brief Poll physical TX completion at most once. A busy DMA or shift
 * register keeps its slab reserved. On error fence before reusing memory.
 */
xlink_status_t xlink_stm32_uart_dma_tx_step(xlink_stm32_uart_dma_t* port);

/** \brief Arm one block or consume at most budget bytes after its completion.
 * Completed data retains its original age through parser backpressure.
 * An RX or DMA error closes admission until provider fencing and recovery.
 */
xlink_status_t xlink_stm32_uart_dma_rx_step(xlink_stm32_uart_dma_t* port,
                                            uint64_t now_us, size_t budget,
                                            size_t* consumed);

/** \brief Close hardware admission and retry fencing until last access is
 * proven. Success retires provider and framing state. The application
 * establishes an isolated generation before reopening the line.
 */
xlink_status_t xlink_stm32_uart_dma_stop(xlink_stm32_uart_dma_t* port);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_STM32_UART_DMA_H */
