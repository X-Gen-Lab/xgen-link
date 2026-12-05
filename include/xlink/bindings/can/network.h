/**
 * \file            network.h
 * \brief           Copy Canonical envelopes between the router and CAN
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_CAN_NETWORK_H
#define XLINK_BINDINGS_CAN_NETWORK_H

#include <xlink/bindings/can/rx.h>
#include <xlink/bindings/can/tx.h>
#include <xlink/network/router.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One destination bound to a segmented TX lane. residence_us is the
 * maximum remaining time permitted in this hop's outgoing queue. Supply the
 * same monotonic clock used by TX and a value within the lane lifetime.
 */
typedef struct {
    xlink_transport_tx_t* tx;
    uint64_t (*now)(void* context);
    void* clock_context;
    uint32_t residence_us;
    uint16_t interface_id;
    uint16_t peer;
    uint8_t lane;
} xlink_network_can_path_t;

/** \brief Immutable mappings by interface and neighboring station. Each
 * matching pair has one preadmitted output. The router chooses the pair and
 * supplies the active transport generation.
 */
typedef struct {
    const xlink_network_can_path_t* paths;
    uint8_t count;
} xlink_network_can_tx_t;

/** \brief Physical RX lane to router link mapping. The lane descriptor and
 * current RX generation are the authority for one adjacent sender. Rebind
 * only after the physical link and both protocol owners have drained.
 */
typedef struct {
    const xlink_transport_rx_lane_t* lane;
    uint64_t generation;
    uint16_t interface_id;
    uint8_t link;
} xlink_network_can_ingress_t;

/** \brief RX callback assembly for one or more segmented inputs. The time
 * provider uses the same clock as the router and RX. Disjoint bindings and
 * authenticated-by-deployment physical neighbors are required.
 */
typedef struct {
    xlink_router_t* router;
    const xlink_network_can_ingress_t* inputs;
    uint64_t (*now)(void* context);
    void* clock_context;
    uint8_t count;
    uint8_t requirements;
} xlink_network_can_rx_t;

/** \brief Origin adapter for a single statically admitted adjacent next hop.
 * The scratch region is exclusive to this callback. hop_limit counts
 * permitted router forwards, excluding this initial physical send.
 */
typedef struct {
    const xlink_network_can_path_t* path;
    uint8_t* scratch;
    uint64_t generation;
    uint16_t capacity;
    uint8_t hop_limit;
    uint8_t requirements;
} xlink_network_can_origin_t;

/** \brief Route output callback for a complete, already sealed envelope.
 * OK hands the bytes to a dedicated transport copy. BUSY preserves router
 * ownership. This function never resets the hop limit.
 */
xlink_status_t xlink_network_can_send(void* context,
                                      const xlink_router_link_t* egress,
                                      uint64_t generation, const uint8_t* wire,
                                      uint16_t size, uint64_t deadline_us);

/** \brief M3 RX callback. Use the installed lane and generation, retain the
 * original exclusive deadline and admit a copy to the router. RX may retain
 * and offer the original again after BUSY.
 */
xlink_status_t
xlink_network_can_accept(void* context,
                         const xlink_transport_rx_record_t* record);

/** \brief Originating logical-record callback with the same signature as
 * xlink_messaging_send_fn. Encode with the configured initial hop limit and
 * submit via COPY. The message and source bytes remain borrowed for this call.
 */
xlink_status_t
xlink_network_can_origin_send(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t deadline_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_CAN_NETWORK_H */
