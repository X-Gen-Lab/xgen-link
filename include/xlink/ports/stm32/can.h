/**
 * \file            can.h
 * \brief           STM32 owner-side CAN mailbox and drain contract
 * \author          X-Gen Lab
 */
#ifndef XLINK_PORTS_STM32_CAN_H
#define XLINK_PORTS_STM32_CAN_H

#include <xlink/bindings/can/tx.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Maximum committed frame count under exclusive mailbox ownership. */
#define XLINK_STM32_CAN_COMMITTED_FRAMES 1U

/** \brief Fixed hardware or software-retirement evidence for one frame. */
typedef enum {
    XLINK_STM32_CAN_IDLE,
    XLINK_STM32_CAN_PENDING,
    XLINK_STM32_CAN_SENT,
    XLINK_STM32_CAN_ABORTED,
    XLINK_STM32_CAN_FAILED,
    XLINK_STM32_CAN_RETIRED
} xlink_stm32_can_tx_state_t;

/** \brief Low-level operations for one bxCAN or FDCAN controller.
 * The board reserves the device exclusively, with any hardware FIFO empty
 * at init. submit copies all octets to the reserved hardware slot before
 * returning OK. Other results leave the controller without new pending work.
 * inspect describes the most recently submitted frame with stale hardware
 * completion flags cleared before reuse. receive writes into the supplied
 * 64-byte storage and borrows it for the call. fence closes IRQ ingress,
 * drains callbacks, disposes of retained frames and stops hardware access.
 * It returns BUSY while any of these actions are pending. The operations
 * run only on the owner and never block or mutate the kernel from an IRQ.
 */
typedef struct {
    xlink_status_t (*submit)(void* context,
                             const xlink_transport_frame_t* frame);
    xlink_status_t (*inspect)(void* context, xlink_stm32_can_tx_state_t* state,
                              bool* bus_off);
    xlink_status_t (*receive)(void* context, uint8_t* storage,
                              xlink_transport_frame_t* frame);
    xlink_status_t (*fence)(void* context);
} xlink_stm32_can_ops_t;

/** \brief Static controller capability. Values and callbacks live through stop.
 * A new generation requires a freshly isolated hardware controller and the
 * product's link-admission decision. Classic-only controllers set fd false.
 */
typedef struct {
    const xlink_stm32_can_ops_t* ops;
    void* context;
    uint64_t generation;
    bool fd;
} xlink_stm32_can_config_t;

/** \brief Terminal physical frame observation with the original ticket.
 * SENT identifies controller-reported transmission. ABORTED identifies
 * controller-reported cancellation. FAILED identifies a terminal controller
 * error. RETIRED admits no wire outcome claim.
 */
typedef struct {
    xlink_transport_ticket_t ticket;
    uint64_t generation;
    xlink_stm32_can_tx_state_t state;
} xlink_stm32_can_event_t;

/** \brief Owner state, zero-initialized before first use. Fields are private.
 */
typedef struct {
    const xlink_stm32_can_config_t* config;
    xlink_transport_ticket_t ticket;
    uint64_t generation;
    bool outstanding;
    bool calling;
    bool stopping;
    bool fenced;
    bool bus_off;
} xlink_stm32_can_t;

/** \brief Bind an isolated, board-configured controller and a fresh generation.
 */
xlink_status_t xlink_stm32_can_init(xlink_stm32_can_t* port,
                                    const xlink_stm32_can_config_t* config);

/** \brief xlink_transport_offer_fn provider. COPIED returns software storage.
 * The occupied physical slot remains outstanding until the owner takes its
 * event. It bounds unavoidable arbitration blocking to one committed frame.
 */
xlink_transport_offer_t
xlink_stm32_can_offer(void* context, const xlink_transport_frame_t* frame,
                      xlink_transport_ticket_t ticket);

/** \brief Sample hardware health and take at most one physical event.
 * NOT_FOUND updates bus_off and preserves event. Bus-off latches until
 * retirement and readmission on a newer generation.
 */
xlink_status_t xlink_stm32_can_poll(xlink_stm32_can_t* port,
                                    xlink_stm32_can_event_t* event,
                                    bool* bus_off);

/** \brief Copy at most one eligible data frame into 64 bytes of storage.
 * Storage is scratch on every return. The view changes only on success.
 * The board supplies ingress time evidence separately in its clock domain.
 */
xlink_status_t xlink_stm32_can_read(xlink_stm32_can_t* port, uint8_t* storage,
                                    xlink_transport_frame_t* frame);

/** \brief Close entry and fence the old device.
 * BUSY retains the port. After the hardware fence, a pending terminal event
 * must be polled before the deployment can release the port state. Stop
 * success preserves the generation watermark. Reuse requires a newer one.
 */
xlink_status_t xlink_stm32_can_stop(xlink_stm32_can_t* port);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_STM32_CAN_H */
