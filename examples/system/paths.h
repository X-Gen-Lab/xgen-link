/**
 * \file            paths.h
 * \brief           Virtual wiring for the four deployment choices
 * \author          X-Gen Lab
 */
#ifndef XLINK_EXAMPLE_SYSTEM_PATHS_H
#define XLINK_EXAMPLE_SYSTEM_PATHS_H

#include "can_link.h"
#include <xlink/bindings/uart/uart.h>
#include <xlink/bindings/udp/udp.h>
#include <xlink/runtime/records.h>
#include <xlink/runtime/system.h>

enum { RECORD_BYTES = 96, TRANSFER_BYTES = 201 };

typedef enum { LOCAL, CAN, UART, UDP } medium_t;

typedef struct {
    xlink_uart_rx_t rx;
    xlink_uart_tx_t tx;
    xlink_uart_tx_config_t tx_config;
    xlink_uart_rx_config_t rx_config;
    uint8_t tx_bytes[TRANSFER_BYTES];
    uint8_t rx_bytes[RECORD_BYTES + 4];
} serial_t;

typedef struct {
    xlink_udp_t udp;
    xlink_udp_config_t config;
    uint8_t datagram[RECORD_BYTES];
    uint8_t rx_bytes[RECORD_BYTES];
    uint16_t pending;
} datagram_t;

typedef struct {
    medium_t medium;
    uint64_t now;
    uint64_t source_expiry;
    uint8_t scratch[RECORD_BYTES];
    xlink_runtime_record_tx_t send;
    xlink_runtime_record_rx_t accept;

    union {
        demo_link_t can;
        serial_t serial;
        datagram_t datagrams;
    } link;
} path_t;

extern const xlink_system_stage_ops_t path_stage;
uint64_t path_clock(void* context);
bool path_ready(void* context, uint64_t now, xlink_exec_window_t* window);
xlink_status_t path_run(void* context, uint64_t now);

#endif /* XLINK_EXAMPLE_SYSTEM_PATHS_H */
