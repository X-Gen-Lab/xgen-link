/**
 * \file            jiaoyang_probe.c
 * \brief           SRAM-only XLink UART DMA probe for the EmbedFire F407 board
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "device.h"

enum {
    HSI_HZ = 16000000,
    UART_BAUD = 115200,
    RESIDENCE_US = 5000000,
    RECORD_SIZE = 4,
    DMA_BLOCK_BYTES = 32,
    RESULT_MAGIC = 0x584C4634,
    ECHO = 1,
    STOP = 2,
    REPLY = 0x80,
    PHASE_RUNNING = 1,
    PHASE_STOPPED = 2,
    PHASE_FAILED = 3
};

typedef struct {
    uint32_t magic;
    uint32_t phase;
    uint32_t error;
    uint32_t echoes;
    uint32_t corrupt_frames;
    uint32_t stop_requests;
    uint32_t rx_enabled_before_stop;
    uint32_t rx_dma_cr;
    uint32_t tx_dma_cr;
    uint32_t usart_cr1;
    uint32_t usart_cr3;
    uint32_t usart_status;
    uint32_t dma_low_status;
    uint32_t dma_high_status;
    uint32_t rx_remaining;
    uint32_t tx_remaining;
    uint32_t tx_fifo_warnings;
} probe_result_t;

/* Read by the debugger after phase is terminal. The probe uses only SRAM. */
static volatile probe_result_t s_result;
static xlink_stm32_uart_dma_t s_port;
static xlink_uart_tx_t s_sender;
static uint8_t s_dma_tx[DMA_BLOCK_BYTES];
static uint8_t s_dma_rx[DMA_BLOCK_BYTES];
static uint8_t s_frame_tx[2U * (RECORD_SIZE + 4U) + 1U];
static uint8_t s_frame_rx[RECORD_SIZE + 4U];
static uint64_t s_now_us;
static uint32_t s_last_ticks;

extern uint32_t __stack_top;
extern uint32_t __bss_start;
extern uint32_t __bss_end;

void reset_handler(void);
static void fault_handler(void);

typedef struct {
    const uint32_t* stack;
    void (*handlers[15])(void);
} core_vectors_t;

__attribute__((
    used, section(".isr_vector"))) static const core_vectors_t s_vectors = {
    &__stack_top,
    {reset_handler, fault_handler, fault_handler, fault_handler, fault_handler,
     fault_handler, 0, 0, 0, 0, fault_handler, fault_handler, 0, fault_handler,
     fault_handler}};

static const IRQn_Type s_uart_lines[] = {USART1_IRQn, DMA2_Stream2_IRQn,
                                         DMA2_Stream7_IRQn};
static xlink_example_irqs_t s_uart_irqs = {.lines = s_uart_lines, .count = 3};

/* USART1 uses DMA2 channel 4, stream 2 RX and stream 7 TX. */
static xlink_example_uart_t s_device = {
    .usart = USART1,
    .tx = {.registers = DMA2_Stream7,
           .status = &DMA2->HISR,
           .clear = &DMA2->HIFCR,
           /* RM0090: direct-mode TX underrun can stall the DMA request
            * without losing its byte. Record FEIF on physical completion. */
           .errors = DMA_HISR_TEIF7 | DMA_HISR_DMEIF7,
           .flags = DMA_HISR_TCIF7 | DMA_HISR_HTIF7 | DMA_HISR_TEIF7 |
                    DMA_HISR_DMEIF7 | DMA_HISR_FEIF7},
    .rx = {.registers = DMA2_Stream2,
           .status = &DMA2->LISR,
           .clear = &DMA2->LIFCR,
           .errors = DMA_LISR_TEIF2 | DMA_LISR_DMEIF2 | DMA_LISR_FEIF2,
           .flags = DMA_LISR_TCIF2 | DMA_LISR_HTIF2 | DMA_LISR_TEIF2 |
                    DMA_LISR_DMEIF2 | DMA_LISR_FEIF2},
    .fence_irq = xlink_example_irq_fence,
    .context = &s_uart_irqs};

static xlink_status_t send_record(const uint8_t data[RECORD_SIZE]) {
    const xlink_record_t reply = {.data = data,
                                  .size = RECORD_SIZE,
                                  .first_us = s_now_us,
                                  .deadline_us = s_now_us + RESIDENCE_US};
    return xlink_uart_tx_submit(&s_sender, &reply, s_now_us);
}

static xlink_status_t accept_request(void* context,
                                     const xlink_record_t* record) {
    (void)context;
    if (record->size != RECORD_SIZE || s_result.stop_requests ||
        (record->data[0] != ECHO && record->data[0] != STOP)) {
        return XLINK_DENIED;
    }
    uint8_t reply[RECORD_SIZE] = {(uint8_t)(REPLY | record->data[0]),
                                  record->data[1], record->data[2],
                                  record->data[3]};
    xlink_status_t status = send_record(reply);
    if (status == XLINK_OK) {
        if (record->data[0] == STOP) {
            ++s_result.stop_requests;
        } else {
            ++s_result.echoes;
        }
    }
    return status;
}

static const xlink_uart_rx_config_t s_receive = {.storage = s_frame_rx,
                                                 .capacity = sizeof s_frame_rx,
                                                 .max_record = RECORD_SIZE,
                                                 .residence_us = RESIDENCE_US,
                                                 .accept = accept_request};
static const xlink_stm32_uart_dma_config_t s_dma_config = {
    .ops = &xlink_example_uart_ops,
    .context = &s_device,
    .tx_data = s_dma_tx,
    .tx_capacity = sizeof s_dma_tx,
    .rx_data = s_dma_rx,
    .rx_capacity = sizeof s_dma_rx,
    .receive = &s_receive};
static const xlink_uart_tx_config_t s_send = {.storage = s_frame_tx,
                                              .capacity = sizeof s_frame_tx,
                                              .max_record = RECORD_SIZE,
                                              .write =
                                                  xlink_stm32_uart_dma_write,
                                              .context = &s_port};

static void finish_probe(uint32_t phase, xlink_status_t error) {
    s_result.rx_dma_cr = DMA2_Stream2->CR;
    s_result.tx_dma_cr = DMA2_Stream7->CR;
    s_result.usart_cr1 = USART1->CR1;
    s_result.usart_cr3 = USART1->CR3;
    s_result.usart_status = USART1->SR;
    s_result.dma_low_status = DMA2->LISR;
    s_result.dma_high_status = DMA2->HISR;
    s_result.rx_remaining = DMA2_Stream2->NDTR;
    s_result.tx_remaining = DMA2_Stream7->NDTR;
    s_result.error = (uint32_t)error;
    __DMB();
    s_result.phase = phase;
    for (;;) {
        __NOP();
    }
}

static void fault_handler(void) {
    s_result.error = XLINK_IO;
    __DMB();
    s_result.phase = PHASE_FAILED;
    for (;;) {
        __NOP();
    }
}

static void configure_hardware(void) {
    /* The debugger resets and halts with HSI and undivided buses selected. */
    if (!(RCC->CR & RCC_CR_HSIRDY) ||
        (RCC->CFGR &
         (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2))) {
        fault_handler();
    }
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_DMA2EN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    RCC->APB2ENR |= RCC_APB2ENR_USART1EN;
    __DSB();

    /* J6/J7 connect the CH340 to PB6 TX and PB7 RX. */
    GPIOB->AFR[0] = (GPIOB->AFR[0] & ~(0xFFUL << 24)) | (0x77UL << 24);
    GPIOB->PUPDR = (GPIOB->PUPDR & ~(0xFUL << 12)) | (1UL << 14);
    GPIOB->MODER = (GPIOB->MODER & ~(0xFUL << 12)) | (0xAUL << 12);

    TIM2->PSC = HSI_HZ / 1000000U - 1U;
    TIM2->ARR = UINT32_MAX;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CR1 = TIM_CR1_CEN;
    USART1->BRR = (HSI_HZ + UART_BAUD / 2U) / UART_BAUD;
    USART1->CR1 = USART_CR1_UE | USART_CR1_RE | USART_CR1_TE;
    DMA2_Stream2->CR = DMA_SxCR_CHSEL_2 | DMA_SxCR_MINC;
    DMA2_Stream7->CR = DMA_SxCR_CHSEL_2 | DMA_SxCR_MINC | DMA_SxCR_DIR_0;
}

static void update_time(void) {
    uint32_t ticks = TIM2->CNT;
    s_now_us += (uint32_t)(ticks - s_last_ticks);
    s_last_ticks = ticks;
}

static void check_progress(xlink_status_t status) {
    if (status != XLINK_OK && status != XLINK_BUSY &&
        status != XLINK_NOT_FOUND) {
        finish_probe(PHASE_FAILED, status);
    }
}

static void require_success(xlink_status_t status) {
    if (status != XLINK_OK) {
        finish_probe(PHASE_FAILED, status);
    }
}

static void run_probe(void) {
    s_result.magic = RESULT_MAGIC;
    configure_hardware();
    require_success(xlink_stm32_uart_dma_init(&s_port, &s_dma_config));
    require_success(xlink_uart_tx_init(&s_sender, &s_send));
    update_time();
    size_t consumed = 0;
    require_success(xlink_stm32_uart_dma_rx_step(&s_port, s_now_us,
                                                 DMA_BLOCK_BYTES, &consumed));
    const uint8_t ready[RECORD_SIZE] = {REPLY, 0, 0, 0xDB};
    require_success(send_record(ready));
    s_result.phase = PHASE_RUNNING;

    for (;;) {
        update_time();
        xlink_status_t tx = xlink_stm32_uart_dma_tx_step(&s_port);
        check_progress(tx);
        if (tx == XLINK_OK && (DMA2->HISR & DMA_HISR_FEIF7)) {
            ++s_result.tx_fifo_warnings;
        }
        if (s_result.stop_requests && !xlink_uart_tx_pending(&s_sender) &&
            tx != XLINK_BUSY) {
            s_result.rx_enabled_before_stop |= DMA2_Stream2->CR & DMA_SxCR_EN;
            xlink_status_t stop = xlink_stm32_uart_dma_stop(&s_port);
            if (stop != XLINK_BUSY) {
                require_success(stop);
                require_success(xlink_uart_tx_deinit(&s_sender));
                finish_probe(PHASE_STOPPED, XLINK_OK);
            }
            continue;
        }
        xlink_status_t rx = xlink_stm32_uart_dma_rx_step(
            &s_port, s_now_us, DMA_BLOCK_BYTES, &consumed);
        if (rx == XLINK_CORRUPT) {
            ++s_result.corrupt_frames;
        } else {
            check_progress(rx);
        }
        check_progress(xlink_uart_tx_step(&s_sender, s_now_us));
    }
}

void reset_handler(void) {
    __disable_irq();
    SCB->VTOR = (uint32_t)(uintptr_t)&s_vectors;
    __DSB();
    __ISB();
    for (uintptr_t address = (uintptr_t)&__bss_start;
         address < (uintptr_t)&__bss_end; address += sizeof(uint32_t)) {
        *(volatile uint32_t*)address = 0;
    }
    run_probe();
}
