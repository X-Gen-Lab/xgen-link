/**
 * \file            rs485.h
 * \brief           Half-duplex direction and physical drain for UART records
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_BINDINGS_RS485_RS485_H
#define XLINK_BINDINGS_RS485_RS485_H

#include <xlink/bindings/uart/uart.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Request transmit direction or return to receive. OK confirms
 * the direction at the provider. BUSY leaves it unchanged. Any other
 * failure makes direction unknown until the product isolates the line.
 */
typedef xlink_status_t (*xlink_rs485_direction_fn)(void* context,
                                                   bool transmit);

/** \brief Check physical completion. OK means the last stop bit has left
 * the device and no driver references the copied work. BUSY keeps the
 * current direction. A FIFO submission or DMA interrupt alone is insufficient.
 */
typedef xlink_status_t (*xlink_rs485_drained_fn)(void* context);

/** \brief The product holds the half-duplex bus grant and controls RX
 * interrupt/echo delivery while driving TX. Times are in microseconds.
 * enable_us follows transmit assertion. hold_us follows physical drain.
 * receive_us follows transmit deassertion before RX can be offered.
 */
typedef struct {
    xlink_uart_tx_config_t uart;
    xlink_rs485_direction_fn direction;
    xlink_rs485_drained_fn drained;
    void* context;
    uint32_t enable_us;
    uint32_t hold_us;
    uint32_t receive_us;
} xlink_rs485_config_t;

/** \brief Caller-owned binding with one TX slot and a single owner.
 * Zero before first init. Configuration remains live through stop.
 */
typedef struct {
    const xlink_rs485_config_t* config;
    xlink_uart_tx_t uart;
    uint64_t now_us;
    uint64_t until_us;
    uint8_t phase;
    bool closing;
    bool calling;
} xlink_rs485_t;

/** \brief Bind an isolated receiver with its transmit driver disabled.
 * The product supplies bus arbitration. Initialization performs no I/O.
 */
xlink_status_t xlink_rs485_init(xlink_rs485_t* bus,
                                const xlink_rs485_config_t* config);

/** \brief Stage one record through the UART COPY contract. The deployment
 * holds an exclusive transmit opportunity throughout servicing this record.
 * BUSY consumes nothing while a previous exchange or guard is active.
 */
xlink_status_t xlink_rs485_submit(void* context, const xlink_record_t* record,
                                  uint64_t now_us);

/** \brief Run one bounded direction, UART prefix, or physical drain step.
 * A partial expiry sends UART's abort before the bus is returned to RX.
 * Guard waits, driver pressure and physical progress return BUSY.
 */
xlink_status_t xlink_rs485_step(xlink_rs485_t* bus, uint64_t now_us);

/** \brief Whether the owner may feed new octets to its separate UART RX. */
bool xlink_rs485_rx_enabled(const xlink_rs485_t* bus);

/** \brief Close admission, abort any partial frame, finish draining, and
 * release the binding only after returning to RX. BUSY retains it for
 * another call. Provider faults require evidence-backed isolation.
 */
xlink_status_t xlink_rs485_stop(xlink_rs485_t* bus, uint64_t now_us);

/** \brief Product evidence to retire an unsendable frame or broken driver.
 * driver_disabled confirms the old transceiver can no longer drive its bus.
 */
typedef struct {
    xlink_uart_isolation_t uart;
    bool driver_disabled;
} xlink_rs485_isolation_t;

/** \brief Drop retained state after physical isolation and peer RX reset.
 * Missing evidence leaves the binding intact and returns DENIED.
 */
xlink_status_t xlink_rs485_discard(xlink_rs485_t* bus,
                                   const xlink_rs485_isolation_t* proof);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_RS485_RS485_H */
