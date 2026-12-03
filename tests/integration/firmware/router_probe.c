/**
 * \file            router_probe.c
 * \brief           Two-interface Cortex-M0 transit router with one busy egress
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "probe.h"
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/runtime.h>

enum {
    UART_PORT = 0,
    SPI_PORT = 1,
    UART_PEER = 0x31,
    SPI_PEER = 0x42,
    MTU = 64,
    SPI_BYTES = MTU + 4,
    COBS_BYTES = MTU + 4
};

/* Independent request and response on each side, including hop-local CRCs.
 * The end-to-end identity and CRC survive the change of binding. */
static const uint8_t s_request_in[] = {
    0x06, 0x12, 0x0a, 0x04, 0x12, 0x01, 0x02, 0x14, 0x04, 0x20,
    0x01, 0x07, 0x02, 0x31, 0x01, 0x01, 0x02, 0x04, 0x0b, 0x70,
    0x69, 0x6e, 0x67, 0x5b, 0xb9, 0xf7, 0x36, 0x78, 0x31, 0x00};
static const uint8_t s_request_out[SPI_BYTES] = {
    0x1a, 0x00, 0x12, 0x0a, 0x03, 0x12, 0x01, 0x00, 0x14, 0x00,
    0x20, 0x01, 0x07, 0x00, 0x31, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x70, 0x69, 0x6e, 0x67, 0x5b, 0xb9, 0xf7, 0x36, 0x0b, 0x3c};
static const uint8_t s_response_in[SPI_BYTES] = {
    0x22, 0x00, 0x13, 0x02, 0x03, 0x1a, 0x14, 0x00, 0x01, 0x00,
    0x20, 0x01, 0x03, 0x00, 0x11, 0x00, 0x00, 0x00, 0x04, 0x00,
    0x81, 0x06, 0x31, 0x00, 0x00, 0x00, 0x07, 0x00, 0x70, 0x6f,
    0x6e, 0x67, 0x9d, 0x6f, 0xe0, 0x36, 0xe0, 0xfd};
static const uint8_t s_response_out[] = {
    0x06, 0x13, 0x02, 0x02, 0x1a, 0x14, 0x02, 0x01, 0x04, 0x20,
    0x01, 0x03, 0x02, 0x11, 0x01, 0x01, 0x02, 0x04, 0x04, 0x81,
    0x06, 0x31, 0x01, 0x01, 0x02, 0x07, 0x0b, 0x70, 0x6f, 0x6e,
    0x67, 0x9d, 0x6f, 0xe0, 0x36, 0x2c, 0xa6, 0x00};

_Alignas(uint64_t) static uint8_t s_network[400];
static xlink_runtime_t* s_runtime;
static xlink_stream_rx_t s_reader;
static uint8_t s_uart_rx[COBS_BYTES - 1], s_uart_tx[COBS_BYTES],
    s_spi_tx[SPI_BYTES];
static size_t s_uart_size;
static unsigned s_spi_attempts;

/* The driver retains its own transmit record after the runtime releases the
 * packet. A busy first attempt consumes no data. */
static xlink_status_t send_spi(void* context, uint32_t neighbor,
                               const uint8_t* packet, size_t size,
                               uint8_t priority) {
    (void)context;
    if (neighbor != SPI_PEER || priority != 2) {
        return XLINK_INVALID;
    }
    if (++s_spi_attempts == 1) {
        return XLINK_BUSY;
    }
    return xlink_spi_encode(packet, size, s_spi_tx, sizeof(s_spi_tx));
}

static xlink_status_t send_uart(void* context, uint32_t neighbor,
                                const uint8_t* packet, size_t size,
                                uint8_t priority) {
    (void)context;
    if (neighbor != UART_PEER || priority != 2) {
        return XLINK_INVALID;
    }
    return xlink_stream_encode(XLINK_STREAM_COBS, packet, size, s_uart_tx,
                               sizeof(s_uart_tx), &s_uart_size);
}

static xlink_status_t ingress(void* port, uint32_t neighbor,
                              const uint8_t* packet, size_t size) {
    const uint8_t* id = port;
    return xlink_runtime_ingress(s_runtime, *id, neighbor, packet, size);
}

static bool exchange(void) {
    uint8_t uart = UART_PORT, spi = SPI_PORT;
    size_t consumed, work;
    const size_t split = 9;
    if (xlink_stream_feed(&s_reader, UART_PEER, s_request_in, split, &consumed,
                          ingress, &uart) != XLINK_OK ||
        consumed != split ||
        xlink_stream_feed(&s_reader, UART_PEER, s_request_in + split,
                          sizeof(s_request_in) - split, &consumed, ingress,
                          &uart) != XLINK_OK ||
        consumed != sizeof(s_request_in) - split ||
        xlink_runtime_poll(s_runtime, 10, 1, &work) != XLINK_BUSY ||
        work != 1 || xlink_runtime_poll(s_runtime, 10, 1, &work) != XLINK_OK ||
        work != 0 || xlink_runtime_poll(s_runtime, 11, 1, &work) != XLINK_OK ||
        work != 1 || s_spi_attempts != 2 ||
        memcmp(s_spi_tx, s_request_out, sizeof(s_spi_tx)) != 0) {
        return false;
    }
    xlink_runtime_stats_t stats;
    return xlink_spi_input(MTU, SPI_PEER, s_response_in, sizeof(s_response_in),
                           ingress, &spi) == XLINK_OK &&
           xlink_runtime_poll(s_runtime, 12, 1, &work) == XLINK_OK &&
           work == 1 && s_uart_size == sizeof(s_response_out) &&
           memcmp(s_uart_tx, s_response_out, sizeof(s_response_out)) == 0 &&
           xlink_runtime_stats(s_runtime, &stats) == XLINK_OK &&
           stats.received == 2 && stats.forwarded == 2 && stats.queued == 0 &&
           stats.backpressure == 1 && stats.dropped == 0;
}

int main(void) {
    static const xlink_queue_class_t queue = {.packet_size = MTU, .count = 2};
    static const xlink_interface_t interfaces[] = {
        {.id = UART_PORT, .max_packet = MTU, .transmit = send_uart},
        {.id = SPI_PORT, .max_packet = MTU, .transmit = send_spi}};
    static const xlink_route_t routes[] = {{.first = 1,
                                            .last = 1,
                                            .interface_id = UART_PORT,
                                            .next_hop = UART_PEER},
                                           {.first = 20,
                                            .last = 20,
                                            .interface_id = SPI_PORT,
                                            .next_hop = SPI_PEER}};
    const xlink_runtime_config_t config = {.interfaces = interfaces,
                                           .interface_count = 2,
                                           .routes = routes,
                                           .route_count = 2,
                                           .queues = &queue,
                                           .queue_class_count = 1,
                                           .forward = true};
    size_t required = 0, alignment;
    bool passed = xlink_runtime_requirements(&config, &required, &alignment) ==
                      XLINK_OK &&
                  xlink_stream_init(&s_reader, XLINK_STREAM_COBS, s_uart_rx,
                                    sizeof(s_uart_rx), MTU) == XLINK_OK &&
                  xlink_runtime_init(&config, s_network, sizeof(s_network),
                                     &s_runtime) == XLINK_OK;
    if (passed) {
        passed = exchange();
        passed = xlink_runtime_destroy(s_runtime) == XLINK_OK && passed;
    }
    return probe_result(passed, required);
}
