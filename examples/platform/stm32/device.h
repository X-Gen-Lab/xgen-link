/**
 * \file            device.h
 * \brief           Private CMSIS bindings for the STM32 reference boards
 * \author          X-Gen Lab
 */
#ifndef XLINK_EXAMPLE_STM32_DEVICE_H
#define XLINK_EXAMPLE_STM32_DEVICE_H

#if defined(STM32F407xx)
#include <stm32f4xx.h>
typedef CAN_TypeDef xlink_example_can_registers_t;
typedef DMA_Stream_TypeDef xlink_example_dma_registers_t;
#elif defined(STM32G474xx)
#include <stm32g4xx.h>
typedef FDCAN_GlobalTypeDef xlink_example_can_registers_t;
typedef DMA_Channel_TypeDef xlink_example_dma_registers_t;
#else
#error Select STM32F407xx or STM32G474xx
#endif

#include <xlink/ports/stm32/can.h>
#include <xlink/ports/stm32/uart_dma.h>

/** \brief Product fence returns OK after closing NVIC or RTOS notifications
 * and all old IRQ work. Keep the peripheral clock available through stop.
 */
typedef xlink_status_t (*xlink_example_fence_fn)(void* context);

typedef struct {
    const IRQn_Type* lines;
    uint8_t count;
} xlink_example_irqs_t;

/* Mask the level source before waking. The owner samples and acknowledges
 * the controller evidence, then rearms that source before waiting again. */
void xlink_example_irq_wake(IRQn_Type line, void (*notify)(void*), void* owner);
xlink_status_t xlink_example_irq_fence(void* context);

typedef struct {
    xlink_example_can_registers_t* registers;
    xlink_example_fence_fn fence_irq;
    void* context;
#if defined(STM32G474xx)
    volatile uint32_t* message_ram;
    uint32_t tx_mask;
    uint8_t marker;
    bool cancelling;
    bool bit_rate_switching;
#else
    bool submitted;
#endif
} xlink_example_can_t;

typedef struct {
    xlink_example_dma_registers_t* registers;
    const volatile uint32_t* status;
    volatile uint32_t* clear;
    uint32_t errors;
    uint32_t flags;
} xlink_example_dma_t;

typedef struct {
    USART_TypeDef* usart;
    xlink_example_dma_t tx;
    xlink_example_dma_t rx;
    xlink_example_fence_fn fence_irq;
    xlink_example_fence_fn isolate_line;
    xlink_status_t (*first_octet_us)(void* context, uint64_t* first_us);
    void* context;
    uint16_t rx_capacity;
    bool tx_pending;
    bool rx_finishing;
} xlink_example_uart_t;

extern const xlink_stm32_can_ops_t xlink_example_can_ops;
extern const xlink_stm32_uart_dma_ops_t xlink_example_uart_ops;

static inline uint32_t xlink_example_pack(const uint8_t* data, uint8_t size,
                                          unsigned offset) {
    uint32_t word = 0;
    for (unsigned i = 0; i < 4U && offset + i < size; ++i) {
        word |= (uint32_t)data[offset + i] << (8U * i);
    }
    return word;
}

static inline void xlink_example_unpack(uint8_t* data, uint8_t size,
                                        unsigned offset, uint32_t word) {
    for (unsigned i = 0; i < 4U && offset + i < size; ++i) {
        data[offset + i] = (uint8_t)(word >> (8U * i));
    }
}

#endif /* XLINK_EXAMPLE_STM32_DEVICE_H */
