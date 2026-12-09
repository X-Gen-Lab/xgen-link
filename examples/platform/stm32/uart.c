/**
 * \file            uart.c
 * \brief           Normal-mode STM32F407 and STM32G474 USART DMA fences
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "device.h"

#if defined(STM32F407xx)
#define DMA_CONFIG(dma)      ((dma)->registers->CR)
#define DMA_ENABLE           DMA_SxCR_EN
#define DMA_COUNT(dma)       ((dma)->registers->NDTR)
#define DMA_TARGET(dma)      ((dma)->registers->PAR)
#define DMA_BUFFER(dma)      ((dma)->registers->M0AR)
#define DMA_MEMORY_INCREMENT DMA_SxCR_MINC
#define DMA_DIRECTION        DMA_SxCR_DIR
#define DMA_TO_DEVICE        DMA_SxCR_DIR_0
#define DMA_OTHER_GEOMETRY                                                     \
    (DMA_SxCR_DBM | DMA_SxCR_CIRC | DMA_SxCR_MSIZE | DMA_SxCR_PSIZE |          \
     DMA_SxCR_PINC | DMA_SxCR_PINCOS | DMA_SxCR_PFCTRL | DMA_SxCR_MBURST |     \
     DMA_SxCR_PBURST)
#define UART_STATE(uart)  ((uart)->SR)
#define UART_TX_REG(uart) ((uart)->DR)
#define UART_RX_REG(uart) ((uart)->DR)
#define UART_WORD_FLAGS   (USART_CR1_M | USART_CR1_PCE)
#define UART_BAD_RX       (USART_SR_PE | USART_SR_FE | USART_SR_NE | USART_SR_ORE)
#define UART_RX_READY     USART_SR_RXNE
#define UART_IDLE         USART_SR_IDLE
#define UART_TC           USART_SR_TC
#else
#define DMA_CONFIG(dma)      ((dma)->registers->CCR)
#define DMA_ENABLE           DMA_CCR_EN
#define DMA_COUNT(dma)       ((dma)->registers->CNDTR)
#define DMA_TARGET(dma)      ((dma)->registers->CPAR)
#define DMA_BUFFER(dma)      ((dma)->registers->CMAR)
#define DMA_MEMORY_INCREMENT DMA_CCR_MINC
#define DMA_DIRECTION        DMA_CCR_DIR
#define DMA_TO_DEVICE        DMA_CCR_DIR
#define DMA_OTHER_GEOMETRY                                                     \
    (DMA_CCR_MEM2MEM | DMA_CCR_CIRC | DMA_CCR_MSIZE | DMA_CCR_PSIZE |          \
     DMA_CCR_PINC)
#define UART_STATE(uart)  ((uart)->ISR)
#define UART_TX_REG(uart) ((uart)->TDR)
#define UART_RX_REG(uart) ((uart)->RDR)
#define UART_WORD_FLAGS                                                        \
    (USART_CR1_M0 | USART_CR1_M1 | USART_CR1_PCE | USART_CR1_FIFOEN)
#define UART_BAD_RX   (USART_ISR_PE | USART_ISR_FE | USART_ISR_NE | USART_ISR_ORE)
#define UART_RX_READY USART_ISR_RXNE
#define UART_IDLE     USART_ISR_IDLE
#define UART_TC       USART_ISR_TC
#endif

static bool valid_dma(const xlink_example_dma_t* dma, bool transmit) {
    if (!dma->registers || !dma->status || !dma->clear || !dma->errors ||
        (dma->flags & dma->errors) != dma->errors) {
        return false;
    }
    uint32_t mode = DMA_CONFIG(dma);
#if defined(STM32F407xx)
    if (dma->registers->FCR & DMA_SxFCR_DMDIS) {
        return false;
    }
#endif
    return (mode & DMA_MEMORY_INCREMENT) &&
           (mode & (DMA_DIRECTION | DMA_OTHER_GEOMETRY)) ==
               (transmit ? DMA_TO_DEVICE : 0U);
}

static bool valid_uart(const USART_TypeDef* uart, uint32_t direction) {
    return (uart->CR1 & (USART_CR1_UE | direction | UART_WORD_FLAGS)) ==
               (USART_CR1_UE | direction) &&
           !(uart->CR2 & USART_CR2_STOP) &&
           !(uart->CR3 & (USART_CR3_CTSE | USART_CR3_HDSEL));
}

static bool dma_active(const xlink_example_dma_t* dma) {
    return dma->registers && (DMA_CONFIG(dma) & DMA_ENABLE) != 0U;
}

static void withdraw(const xlink_example_dma_t* dma) {
    if (dma_active(dma)) {
        DMA_CONFIG(dma) &= ~(uint32_t)DMA_ENABLE;
    }
}

static void clear_receive(USART_TypeDef* uart) {
#if defined(STM32F407xx)
    /* On F4 the prescribed status/data read clears IDLE and line errors.
     * Execute it while DMA is stopped and the product bounds new octets. */
    (void)uart->SR;
    (void)uart->DR;
#else
    if (uart->ISR & USART_ISR_RXNE) {
        uart->RQR = USART_RQR_RXFRQ;
    }
    uart->ICR = USART_ICR_IDLECF | USART_ICR_ORECF | USART_ICR_FECF |
                USART_ICR_NECF | USART_ICR_PECF;
#endif
}

static void prepare(const xlink_example_dma_t* dma,
                    volatile uint32_t* peripheral, const uint8_t* data,
                    uint16_t size) {
    *dma->clear = dma->flags;
    DMA_TARGET(dma) = (uint32_t)(uintptr_t)peripheral;
    DMA_BUFFER(dma) = (uint32_t)(uintptr_t)data;
    DMA_COUNT(dma) = size;
    __DSB();
    DMA_CONFIG(dma) |= DMA_ENABLE;
}

static xlink_status_t start_tx(void* context, const uint8_t* data,
                               uint16_t size) {
    xlink_example_uart_t* device = context;
    USART_TypeDef* uart = device->usart;
    const xlink_example_dma_t* dma = &device->tx;
    if (!valid_dma(dma, true) || !valid_uart(uart, USART_CR1_TE)) {
        return XLINK_DENIED;
    }
    if (dma_active(dma) || (uart->CR3 & USART_CR3_DMAT)) {
        return XLINK_BUSY;
    }
#if defined(STM32F407xx)
    uart->SR = ~(uint32_t)USART_SR_TC;
#else
    uart->ICR = USART_ICR_TCCF;
#endif
    prepare(dma, &UART_TX_REG(uart), data, size);
    uart->CR3 |= USART_CR3_DMAT;
    device->tx_pending = true;
    return XLINK_OK;
}

static xlink_status_t finish_tx(void* context) {
    xlink_example_uart_t* device = context;
    const xlink_example_dma_t* dma = &device->tx;
    if (*dma->status & dma->errors) {
        return XLINK_IO;
    }
    if (DMA_COUNT(dma) != 0U || dma_active(dma) ||
        !(UART_STATE(device->usart) & UART_TC)) {
        return XLINK_BUSY;
    }
    device->usart->CR3 &= ~(uint32_t)USART_CR3_DMAT;
    __DSB();
    device->tx_pending = false;
    return XLINK_OK;
}

static xlink_status_t start_rx(void* context, uint8_t* data, uint16_t size) {
    xlink_example_uart_t* device = context;
    USART_TypeDef* uart = device->usart;
    const xlink_example_dma_t* dma = &device->rx;
    if (!valid_dma(dma, false) || !valid_uart(uart, USART_CR1_RE)) {
        return XLINK_DENIED;
    }
    if (dma_active(dma) || (uart->CR3 & USART_CR3_DMAR)) {
        return XLINK_BUSY;
    }
    if (UART_STATE(uart) & (UART_BAD_RX | UART_RX_READY)) {
        return XLINK_IO;
    }
    if (UART_STATE(uart) & UART_IDLE) {
        clear_receive(uart);
    }
    prepare(dma, &UART_RX_REG(uart), data, size);
    device->rx_capacity = size;
    uart->CR3 |= USART_CR3_DMAR;
    return XLINK_OK;
}

static xlink_status_t finish_rx(void* context, uint16_t* size,
                                uint64_t* first_us) {
    xlink_example_uart_t* device = context;
    USART_TypeDef* uart = device->usart;
    const xlink_example_dma_t* dma = &device->rx;
    const uint32_t state = UART_STATE(uart);
    if ((*dma->status & dma->errors) || (state & UART_BAD_RX)) {
        return XLINK_IO;
    }
    if (!device->rx_finishing) {
        if (!(state & UART_IDLE) && DMA_COUNT(dma) != 0U) {
            return XLINK_BUSY;
        }
        uart->CR3 &= ~(uint32_t)USART_CR3_DMAR;
        withdraw(dma);
        device->rx_finishing = true;
    }
    if (dma_active(dma)) {
        return XLINK_BUSY;
    }
    __DSB();
    uint32_t remaining = DMA_COUNT(dma);
    if (remaining > device->rx_capacity ||
        (UART_STATE(uart) & (UART_BAD_RX | UART_RX_READY))) {
        return XLINK_IO;
    }
    *size = (uint16_t)(device->rx_capacity - remaining);
    if (device->first_octet_us && *size) {
        xlink_status_t status =
            device->first_octet_us(device->context, first_us);
        if (status != XLINK_OK && status != XLINK_NOT_FOUND) {
            return status;
        }
    }
    clear_receive(uart);
    device->rx_finishing = false;
    return XLINK_OK;
}

static xlink_status_t fence(void* context) {
    xlink_example_uart_t* device = context;
    USART_TypeDef* uart = device->usart;
    /* Close IRQ entry before touching the DMA descriptors. Product NVIC
     * fencing also drains already-dispatched callbacks. */
    xlink_status_t status = device->fence_irq(device->context);
    if (status != XLINK_OK) {
        return status;
    }
    uart->CR3 &= ~(uint32_t)(USART_CR3_DMAR | USART_CR3_DMAT);
    withdraw(&device->rx);
    withdraw(&device->tx);
    if (dma_active(&device->rx) || dma_active(&device->tx)) {
        return XLINK_BUSY;
    }
    __DSB();
    if (device->tx_pending && !(UART_STATE(uart) & UART_TC)) {
        if (!device->isolate_line) {
            return XLINK_BUSY;
        }
        status = device->isolate_line(device->context);
        if (status != XLINK_OK) {
            return status;
        }
    }
    uart->CR1 &= ~(uint32_t)(USART_CR1_RE | USART_CR1_TE);
    clear_receive(uart);
    if (device->rx.clear) {
        *device->rx.clear = device->rx.flags;
    }
    if (device->tx.clear) {
        *device->tx.clear = device->tx.flags;
    }
    __DSB();
    device->tx_pending = false;
    device->rx_finishing = false;
    return XLINK_OK;
}

const xlink_stm32_uart_dma_ops_t xlink_example_uart_ops = {
    .start_tx = start_tx,
    .finish_tx = finish_tx,
    .start_rx = start_rx,
    .finish_rx = finish_rx,
    .fence = fence};
