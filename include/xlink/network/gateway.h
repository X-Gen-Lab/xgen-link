/**
 * \file            gateway.h
 * \brief           Statically authorized cross-domain RPC proxy
 * \author          X-Gen Lab
 */
#ifndef XLINK_NETWORK_GATEWAY_H
#define XLINK_NETWORK_GATEWAY_H

#include <xlink/messaging/delivery.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief A fully qualified unicast RPC destination. */
typedef struct {
    uint16_t domain;
    uint16_t node;
    uint16_t endpoint;
} xlink_gateway_address_t;

/** \brief Edge of the complete product-installed proxy graph. Rank is
 * positive, constant per upstream address and decreases at each proxy hop.
 * A downstream address with no outbound proxy edge is a terminal service.
 */
typedef struct {
    xlink_gateway_address_t upstream;
    xlink_gateway_address_t downstream;
    uint8_t rank;
} xlink_gateway_edge_t;

/** \brief Codes reserved by the proxy's RESPONSE schema. Other service
 * results are forwarded unchanged. A nested proxy can relay these codes.
 */
typedef enum {
    XLINK_GATEWAY_DOWNSTREAM_TIMEOUT = 0xf0,
    XLINK_GATEWAY_DOWNSTREAM_CANCELLED = 0xf1,
    XLINK_GATEWAY_DOWNSTREAM_UNREACHABLE = 0xf2,
    XLINK_GATEWAY_DOWNSTREAM_FAILED = 0xf3,
    XLINK_GATEWAY_INVALID_RESULT = 0xf4,
    XLINK_GATEWAY_UPSTREAM_DEADLINE = 0xf5
} xlink_gateway_outcome_t;

typedef struct xlink_gateway xlink_gateway_t;

/** \brief Product authorization for the exact rule and its request bytes.
 * OK supplies a proven exclusive upstream deadline on the gateway clock.
 * Retries of one token must supply the original deadline. A BUSY callback
 * consumes no request and assigns no transaction; other failures are terminal.
 * Payload is borrowed only for this call. The callback cannot reenter.
 */
typedef xlink_status_t (*xlink_gateway_admit_fn)(
    void* context, xlink_delivery_token_t token, const uint8_t* payload,
    uint16_t size, uint64_t now_us, uint64_t* upstream_deadline_us);

/** \brief Exact bindings of one RPC relay. Both delivery engines and their
 * identity allocators are distinct and already initialized. Keep the engines
 * and binding tables installed until the gateway closes. The selected M4
 * bindings use this rule as callback context. Product admission authorizes
 * both trust domains and the common application schema. Time values are
 * microseconds. upstream_reply_us reserves the full upstream return path,
 * including owner scheduling, and covers upstream delivery residence_us.
 */
typedef struct {
    xlink_gateway_t* gateway;
    xlink_delivery_t* upstream;
    xlink_delivery_t* downstream;
    xlink_gateway_admit_fn admit;
    void* context;
    uint32_t max_downstream_us;
    uint32_t upstream_reply_us;
    uint8_t upstream_binding;
    uint8_t downstream_binding;
    uint8_t edge;
} xlink_gateway_rule_t;

/** \brief Supply a disjoint result buffer and capacity for each association.
 * A zero capacity is valid for a service with no result bytes. Remaining
 * fields belong to the gateway. The buffers live through close.
 */
typedef struct {
    uint8_t* response;
    uint16_t response_capacity;
    uint16_t response_size;
    const xlink_gateway_rule_t* rule;
    xlink_delivery_token_t upstream;
    xlink_delivery_token_t downstream;
    uint64_t downstream_deadline_us;
    uint64_t result_deadline_us;
    uint8_t code;
    uint8_t state;
} xlink_gateway_slot_t;

/** \brief Immutable deployment borrowed through close. Install the same
 * complete edges graph on participating gateways. A rule binds to one edge.
 * Gateway storage is disjoint from delivery storage and callback contexts.
 * The single owner steps both engines and the gateway. The monotonic clock
 * is shared with both delivery engines and its callback cannot reenter.
 */
typedef struct {
    const xlink_gateway_edge_t* edges;
    const xlink_gateway_rule_t* rules;
    xlink_gateway_slot_t* slots;
    uint64_t (*now)(void* context);
    void* clock_context;
    uint8_t edge_count;
    uint8_t rule_count;
    uint8_t slot_count;
} xlink_gateway_config_t;

/** \brief Zero-initialize once. Members belong to the gateway. */
struct xlink_gateway {
    const xlink_gateway_config_t* config;
    uint64_t now_us;
    uint8_t cursor;
    bool closing;
    bool calling;
};

/** \brief Validate every static edge and prove termination using its rank.
 * No scratch storage is required. Non-decreasing proxy edges return DENIED.
 */
xlink_status_t xlink_gateway_check_edges(const xlink_gateway_edge_t* edges,
                                         uint8_t count);

/** \brief Validate the full graph, exact bindings, capacities and storage
 * before enabling admission. Failure leaves caller storage unchanged.
 */
xlink_status_t xlink_gateway_init(xlink_gateway_t* gateway,
                                  const xlink_gateway_config_t* config);

/** \brief M4 upstream REQUEST handler. Return BUSY without allocating a
 * downstream identity if all suitable associations are in use. Submit a
 * new downstream request with its own identity before reporting acceptance.
 * Its deadline leaves the configured upstream reply reserve.
 */
xlink_status_t xlink_gateway_receive(void* context,
                                     xlink_delivery_token_t token,
                                     const uint8_t* payload, uint16_t size);

/** \brief M4 downstream terminal callback. Copy the result into its matching
 * bounded association. Stale tokens have no effect. Do not call directly.
 */
void xlink_gateway_complete(void* context, xlink_delivery_token_t token,
                            xlink_status_t status, uint8_t code,
                            const uint8_t* payload, uint16_t size);

/** \brief Publish at most budget results or cancel overdue downstream waits
 * outside delivery callbacks. Report the number of associations serviced.
 * BUSY retains the association. A missed result deadline reports the
 * reserved UPSTREAM_DEADLINE outcome through the upstream result cache.
 */
xlink_status_t xlink_gateway_step(xlink_gateway_t* gateway, size_t budget,
                                  size_t* worked);

/** \brief Close admission. If BUSY, continue stepping to settle both legs,
 * then call close again. Stop the delivery/transport producers separately
 * and drain their copies before reclaiming the corresponding storage.
 */
xlink_status_t xlink_gateway_close(xlink_gateway_t* gateway);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_NETWORK_GATEWAY_H */
