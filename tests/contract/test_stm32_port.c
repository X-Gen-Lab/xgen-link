/**
 * \file            test_stm32_port.c
 * \brief           Check STM32 mailbox, DMA and shutdown contracts
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/stm32/can.h>
#include <xlink/ports/stm32/uart_dma.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "STM32 contract failed at %d: %s\n", __LINE__,     \
                    #condition);                                               \
            exit(1);                                                           \
        }                                                                      \
    } while (0)

typedef struct {
    uint8_t mailbox[XLINK_TRANSPORT_FD_MTU];
    uint8_t mailbox_size;
    uint32_t mailbox_id;
    unsigned commitments;
    xlink_stm32_can_tx_state_t state;
    bool bus_off;
    bool stopping;
    bool can_fenced;
    bool can_reenter;
    xlink_stm32_can_t* can;
    bool rx_ready;
    const uint8_t* tx_dma;
    uint8_t* rx_dma;
    uint16_t tx_count;
    uint16_t rx_count;
    uint16_t rx_capacity;
    uint64_t capture_us;
    bool tx_wire_idle;
    bool tx_done;
    bool rx_error;
    bool irq_drained;
    bool rx_last_access;
    bool tx_last_access;
    bool line_isolated;
    unsigned deliveries;
    bool hold;
} device_t;

static xlink_status_t write_can(void* context,
                                const xlink_transport_frame_t* frame) {
    device_t* device = context;
    if (device->can_reenter) {
        CHECK(xlink_stm32_can_stop(device->can) == XLINK_BUSY);
    }
    if (device->bus_off) {
        return XLINK_IO;
    }
    if (device->state == XLINK_STM32_CAN_PENDING) {
        return XLINK_BUSY;
    }
    memcpy(device->mailbox, frame->data, frame->size);
    device->mailbox_size = frame->size;
    device->mailbox_id = frame->can_id;
    ++device->commitments;
    device->state = XLINK_STM32_CAN_PENDING;
    return XLINK_OK;
}

static xlink_status_t
inspect_can(void* context, xlink_stm32_can_tx_state_t* state, bool* off) {
    device_t* device = context;
    *state = device->state;
    *off = device->bus_off;
    return XLINK_OK;
}

static xlink_status_t read_can(void* context, uint8_t* data,
                               xlink_transport_frame_t* frame) {
    device_t* device = context;
    if (!device->rx_ready) {
        return XLINK_NOT_FOUND;
    }
    device->rx_ready = false;
    data[0] = 92;
    *frame = (xlink_transport_frame_t){.can_id = 55,
                                       .data = data,
                                       .size = 1,
                                       .flags = XLINK_TRANSPORT_EXTENDED};
    return XLINK_OK;
}

static xlink_status_t fence_can(void* context) {
    device_t* device = context;
    device->stopping = true;
    return device->can_fenced ? XLINK_OK : XLINK_BUSY;
}

static void mailbox(void) {
    device_t device = {.state = XLINK_STM32_CAN_IDLE};
    const xlink_stm32_can_ops_t ops = {write_can, inspect_can, read_can,
                                       fence_can};
    xlink_stm32_can_config_t config = {
        .ops = &ops, .context = &device, .generation = 11, .fd = false};
    xlink_stm32_can_t can = {0};
    device.can = &can;
    CHECK(xlink_stm32_can_init(&can, &config) == XLINK_OK);
    uint8_t data[XLINK_TRANSPORT_FD_MTU] = {2, 3, 4};
    xlink_transport_frame_t frame = {.can_id = 76,
                                     .data = data,
                                     .size = 3,
                                     .flags = XLINK_TRANSPORT_EXTENDED |
                                              XLINK_TRANSPORT_FD};
    const xlink_transport_ticket_t first = {21, 1, 0x1234};
    const xlink_transport_ticket_t second = {21, 2, 0x1234};
    CHECK(xlink_stm32_can_offer(&can, &frame, first) == XLINK_TRANSPORT_FAILED);
    frame.flags = XLINK_TRANSPORT_EXTENDED;
    device.can_reenter = true;
    CHECK(xlink_stm32_can_offer(&can, &frame, first) == XLINK_TRANSPORT_COPIED);
    data[0] = 100;
    CHECK(device.mailbox[0] == 2 && device.mailbox_size == 3);
    CHECK(xlink_stm32_can_offer(&can, &frame, second) == XLINK_TRANSPORT_BUSY);
    bool off = true;
    xlink_stm32_can_event_t event = {.generation = 87};
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_NOT_FOUND);
    CHECK(event.generation == 87 && !off);
    device.state = XLINK_STM32_CAN_SENT;
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_OK);
    CHECK(event.generation == 11 && event.state == XLINK_STM32_CAN_SENT &&
          event.ticket.issuer == first.issuer &&
          event.ticket.serial == first.serial &&
          event.ticket.generation == first.generation);
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_NOT_FOUND);
    device.rx_ready = true;
    xlink_transport_frame_t received;
    CHECK(xlink_stm32_can_read(&can, data, &received) == XLINK_OK);
    CHECK(received.can_id == 55 && received.size == 1 &&
          received.data == data && data[0] == 92);
    CHECK(xlink_stm32_can_offer(&can, &frame, second) ==
          XLINK_TRANSPORT_COPIED);
    device.bus_off = true;
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_NOT_FOUND && off);
    CHECK(xlink_stm32_can_stop(&can) == XLINK_BUSY && device.stopping);
    CHECK(xlink_stm32_can_offer(&can, &frame, first) == XLINK_TRANSPORT_FAILED);
    CHECK(xlink_stm32_can_read(&can, data, &received) == XLINK_DENIED);
    device.can_fenced = true;
    CHECK(xlink_stm32_can_stop(&can) == XLINK_BUSY);
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_OK &&
          event.ticket.serial == second.serial &&
          event.state == XLINK_STM32_CAN_RETIRED);
    CHECK(xlink_stm32_can_stop(&can) == XLINK_OK);
    CHECK(xlink_stm32_can_init(&can, &config) == XLINK_DENIED);
    config.generation = 12;
    config.fd = true;
    device.bus_off = false;
    device.state = XLINK_STM32_CAN_IDLE;
    CHECK(xlink_stm32_can_init(&can, &config) == XLINK_OK);
    uint8_t payload[12] = {15};
    frame = (xlink_transport_frame_t){.can_id = XLINK_CAN_EXTENDED_ID_MAX,
                                      .data = payload,
                                      .size = sizeof(payload),
                                      .flags = XLINK_TRANSPORT_EXTENDED |
                                               XLINK_TRANSPORT_FD};
    CHECK(xlink_stm32_can_offer(&can, &frame, first) == XLINK_TRANSPORT_COPIED);
    CHECK(device.mailbox_size == 12 && device.mailbox[0] == 15);
    device.state = XLINK_STM32_CAN_ABORTED;
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_OK &&
          event.generation == 12 && event.state == XLINK_STM32_CAN_ABORTED);
    CHECK(xlink_stm32_can_stop(&can) == XLINK_OK);
}

static uint64_t clock_us(void* context) {
    return *(const uint64_t*)context;
}

static void bounded_commitment(void) {
    device_t device = {.state = XLINK_STM32_CAN_IDLE, .can_fenced = true};
    const xlink_stm32_can_ops_t ops = {write_can, inspect_can, read_can,
                                       fence_can};
    const xlink_stm32_can_config_t binding = {
        .ops = &ops, .context = &device, .generation = 1};
    xlink_stm32_can_t can = {0};
    CHECK(xlink_stm32_can_init(&can, &binding) == XLINK_OK);

    const xlink_transport_tx_lane_t lanes[] = {
        {.can_id = 92,
         .generation = 1,
         .max_record = 96,
         .max_lifetime_us = 1000,
         .residence_us = 100,
         .period_us = 100,
         .burst = 1,
         .mode = XLINK_TRANSPORT_SEGMENT_CLASSIC},
        {.can_id = 51,
         .generation = 2,
         .max_record = 8,
         .max_lifetime_us = 1000,
         .residence_us = 100,
         .period_us = 100,
         .burst = 1,
         .mode = XLINK_TRANSPORT_COMPACT}};
    uint8_t background[96] = {3}, critical[8] = {4}, frame[8];
    uint8_t copy_background[sizeof(background)],
        copy_critical[sizeof(critical)];
    xlink_transport_tx_slot_t slots[] = {
        {.copy_data = copy_background,
         .copy_capacity = sizeof(copy_background)},
        {.copy_data = copy_critical, .copy_capacity = sizeof(copy_critical)}};
    uint64_t now = 1;
    const xlink_transport_tx_config_t schedule = {
        .lanes = lanes,
        .slots = slots,
        .count = 2,
        .max_active = 2,
        .frame_data = frame,
        .frame_capacity = sizeof(frame),
        .now = clock_us,
        .clock_context = &now,
        .offer = xlink_stm32_can_offer,
        .driver_context = &can};
    const xlink_transport_tx_record_t background_record = {
        .data = background, .size = sizeof(background), .deadline_us = 1000};
    const xlink_transport_tx_record_t critical_record = {
        .data = critical, .size = sizeof(critical), .deadline_us = 200};
    xlink_transport_tx_t tx = {0};
    CHECK(xlink_transport_tx_init(&tx, &schedule) == XLINK_OK);
    CHECK(xlink_transport_tx_submit(&tx, 0, 1, &background_record) == XLINK_OK);
    size_t worked;
    CHECK(xlink_transport_tx_step(&tx, 8, &worked) == XLINK_OK &&
          device.commitments == 1 && device.mailbox_id == 92);
    CHECK(xlink_transport_tx_submit(&tx, 1, 2, &critical_record) == XLINK_OK);
    CHECK(xlink_transport_tx_step(&tx, 8, &worked) == XLINK_OK &&
          device.commitments == 1);

    device.state = XLINK_STM32_CAN_SENT;
    xlink_stm32_can_event_t event;
    bool off = false;
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_OK &&
          event.ticket.generation == 1);
    CHECK(xlink_transport_tx_writable(&tx, 0, 1) == XLINK_OK);
    CHECK(xlink_transport_tx_writable(&tx, 1, 2) == XLINK_OK);
    CHECK(xlink_transport_tx_step(&tx, 1, &worked) == XLINK_OK && worked == 1 &&
          device.commitments == 2 && device.mailbox_id == 51 &&
          device.mailbox[0] == 4);
    device.state = XLINK_STM32_CAN_FAILED;
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_OK &&
          event.ticket.generation == 2 &&
          event.state == XLINK_STM32_CAN_FAILED);
    CHECK(xlink_stm32_can_poll(&can, &event, &off) == XLINK_NOT_FOUND);
    CHECK(xlink_transport_tx_stop(&tx, 0, 1) == XLINK_OK);
    CHECK(xlink_transport_tx_stop(&tx, 1, 2) == XLINK_OK);
    CHECK(xlink_transport_tx_deinit(&tx) == XLINK_OK);
    CHECK(xlink_stm32_can_stop(&can) == XLINK_OK);
}

static xlink_status_t start_tx(void* context, const uint8_t* bytes,
                               uint16_t count) {
    device_t* device = context;
    CHECK(!device->tx_dma || device->tx_last_access);
    device->tx_dma = bytes;
    device->tx_count = count;
    device->tx_last_access = false;
    device->tx_done = false;
    device->tx_wire_idle = false;
    return XLINK_OK;
}

static xlink_status_t finish_tx(void* context) {
    device_t* device = context;
    if (!device->tx_done || !device->tx_wire_idle) {
        return XLINK_BUSY;
    }
    CHECK(device->tx_last_access);
    return XLINK_OK;
}

static xlink_status_t start_rx(void* context, uint8_t* bytes, uint16_t count) {
    device_t* device = context;
    CHECK(!device->rx_dma || device->rx_last_access);
    device->rx_dma = bytes;
    device->rx_capacity = count;
    device->rx_last_access = false;
    return XLINK_OK;
}

static xlink_status_t finish_rx(void* context, uint16_t* count,
                                uint64_t* first_us) {
    device_t* device = context;
    if (device->rx_error) {
        return XLINK_IO;
    }
    if (!device->rx_last_access) {
        return XLINK_BUSY;
    }
    *count = device->rx_count;
    if (device->capture_us) {
        *first_us = device->capture_us;
    }
    return XLINK_OK;
}

static xlink_status_t fence_uart(void* context) {
    device_t* device = context;
    device->stopping = true;
    return device->irq_drained && device->rx_last_access &&
                   device->tx_last_access &&
                   (device->tx_wire_idle || device->line_isolated)
               ? XLINK_OK
               : XLINK_BUSY;
}

static xlink_status_t accept(void* data, const xlink_record_t* record) {
    device_t* device = data;
    CHECK(record->size == 3 && record->data[0] == 5);
    CHECK(record->first_us == 3 && record->deadline_us == 153);
    if (device->hold) {
        return XLINK_BUSY;
    }
    ++device->deliveries;
    return XLINK_OK;
}

static void dma_line(void) {
    device_t device = {.hold = true};
    uint8_t tx[8], rx[32], decoded[20];
    const xlink_stm32_uart_dma_ops_t ops = {start_tx, finish_tx, start_rx,
                                            finish_rx, fence_uart};
    const xlink_uart_rx_config_t framing = {.storage = decoded,
                                            .capacity = sizeof(decoded),
                                            .max_record = 12,
                                            .residence_us = 150,
                                            .accept = accept,
                                            .context = &device};
    const xlink_stm32_uart_dma_config_t config = {.ops = &ops,
                                                  .context = &device,
                                                  .tx_data = tx,
                                                  .tx_capacity = sizeof(tx),
                                                  .rx_data = rx,
                                                  .rx_capacity = sizeof(rx),
                                                  .receive = &framing};
    xlink_stm32_uart_dma_t port = {0};
    CHECK(xlink_stm32_uart_dma_init(&port, &config) == XLINK_OK);
    uint8_t bytes[10] = {5, 7, 8, 9};
    size_t result = 0;
    CHECK(xlink_stm32_uart_dma_write(&port, bytes, sizeof(bytes), &result) ==
              XLINK_OK &&
          result == 8 && device.tx_count == 8);
    bytes[0] = 0;
    CHECK(device.tx_dma == tx && tx[0] == 5);
    CHECK(xlink_stm32_uart_dma_write(&port, bytes, 2, &result) == XLINK_BUSY &&
          result == 8);
    device.tx_done = true;
    device.tx_last_access = true;
    CHECK(xlink_stm32_uart_dma_tx_step(&port) == XLINK_BUSY);
    CHECK(xlink_stm32_uart_dma_write(&port, bytes, 2, &result) == XLINK_BUSY);
    device.tx_wire_idle = true;
    CHECK(xlink_stm32_uart_dma_tx_step(&port) == XLINK_OK);
    CHECK(xlink_stm32_uart_dma_tx_step(&port) == XLINK_NOT_FOUND);
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 2, 8, &result) == XLINK_OK &&
          result == 0);
    CHECK(device.rx_dma == rx && device.rx_capacity == sizeof(rx));
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 3, 8, &result) == XLINK_BUSY &&
          result == 0);
    const uint8_t payload[3] = {5, 1, 2};
    size_t framed = 0;
    CHECK(xlink_uart_encode(payload, sizeof(payload), rx, sizeof(rx),
                            &framed) == XLINK_OK);
    device.rx_count = (uint16_t)framed;
    device.capture_us = 3;
    device.rx_last_access = true;
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 4, 2, &result) == XLINK_OK &&
          result == 2);
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 5, 16, &result) == XLINK_BUSY &&
          result == framed - 2);
    device.hold = false;
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 6, 16, &result) == XLINK_OK &&
          result == 0 && device.deliveries == 1);
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 7, 16, &result) == XLINK_OK);
    CHECK(xlink_stm32_uart_dma_write(&port, bytes, 2, &result) == XLINK_OK);
    device.rx_error = true;
    CHECK(xlink_stm32_uart_dma_rx_step(&port, 8, 16, &result) == XLINK_IO);
    CHECK(xlink_stm32_uart_dma_write(&port, bytes, 2, &result) == XLINK_IO);
    CHECK(xlink_stm32_uart_dma_stop(&port) == XLINK_BUSY && device.stopping);
    device.irq_drained = true;
    CHECK(xlink_stm32_uart_dma_stop(&port) == XLINK_BUSY);
    device.rx_last_access = true;
    CHECK(xlink_stm32_uart_dma_stop(&port) == XLINK_BUSY);
    device.tx_last_access = true;
    CHECK(xlink_stm32_uart_dma_stop(&port) == XLINK_BUSY);
    device.line_isolated = true;
    CHECK(xlink_stm32_uart_dma_stop(&port) == XLINK_OK &&
          device.deliveries == 1);
}

int main(void) {
    mailbox();
    bounded_commitment();
    dma_line();
    puts("STM32 mailbox and DMA contracts passed");
    return 0;
}
