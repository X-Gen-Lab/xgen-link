/**
 * \file            session.h
 * \brief           Directional authenticated sessions and durable nonce leases
 * \author          X-Gen Lab
 */
#ifndef XLINK_SECURITY_SESSION_H
#define XLINK_SECURITY_SESSION_H

#include <stdbool.h>
#include <xlink/codec/protected.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Stable identifier for actual provisioned key material. */
#define XLINK_SECURITY_KEY_ID_SIZE 16U
/** \brief RFC 8439 nonce bytes, a 32-bit prefix and 64-bit counter. */
#define XLINK_SECURITY_NONCE_SIZE 12U
/** \brief RFC 8439 authentication tag bytes. */
#define XLINK_SECURITY_TAG_SIZE 16U

/** \brief Synchronous AEAD provider for ChaCha20-Poly1305. Values are borrowed
 * through return. seal must support an identical input/output span. open
 * returns DENIED for an invalid tag and may have touched output on failure.
 * AAD is the concatenation of aad and extra_aad, with an empty second span
 * for end-to-end scope. The provider holds the key and returns its stable
 * actual-key namespace, independent of handle or association ID.
 */
typedef struct {
    const uint8_t* (*key_namespace)(void* key_context);
    xlink_status_t (*seal)(void* key_context,
                           const uint8_t nonce[XLINK_SECURITY_NONCE_SIZE],
                           const uint8_t* aad, size_t aad_size,
                           const uint8_t* extra_aad, size_t extra_size,
                           const uint8_t* in, size_t size, uint8_t* out,
                           uint8_t tag[XLINK_SECURITY_TAG_SIZE]);
    xlink_status_t (*open)(void* key_context,
                           const uint8_t nonce[XLINK_SECURITY_NONCE_SIZE],
                           const uint8_t* aad, size_t aad_size,
                           const uint8_t* extra_aad, size_t extra_size,
                           const uint8_t* in, size_t size, uint8_t* out,
                           const uint8_t tag[XLINK_SECURITY_TAG_SIZE]);
} xlink_security_aead_t;

/** \brief Atomically reserve [first, first + count) for this actual key
 * namespace and nonce prefix. Publish first only after the new exclusive
 * bound is durable. Concurrent issuers must get disjoint ranges. A missing
 * recovery record must fail closed unless the namespace is proved fresh.
 */
typedef xlink_status_t (*xlink_security_reserve_fn)(
    void* context, const uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE],
    uint32_t prefix, uint32_t count, uint64_t* first);

/** \brief Product-owned durable allocator binding. A key's aliases share the
 * same namespace and prefix, or use provably disjoint nonce prefixes.
 */
typedef struct {
    xlink_security_reserve_fn reserve;
    void* context;
    uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE];
    uint32_t nonce_prefix;
    uint32_t lease_size;
} xlink_security_counter_config_t;

/** \brief Caller-owned volatile lease, zero-initialized. Share it across
 * aliases in one owner. Independent owners use the same atomic provider.
 * The all-ones counter remains unissued. Internal members are private.
 */
typedef struct {
    const xlink_security_counter_config_t* config;
    uint64_t next;
    uint64_t limit;
    bool failed;
    bool reserving;
} xlink_security_counter_t;

/** \brief Direction bound to one trusted subject and one authorized record
 * class. The wire association selects this binding on ingress. max_record
 * counts the complete protected envelope. clock_domain supplies the static
 * domain for a sampling stamp. All pointers outlive the session.
 */
typedef struct {
    const xlink_security_aead_t* aead;
    void* key_context;
    uint64_t source_generation;
    uint64_t target_generation;
    uint32_t subject;
    uint32_t association;
    uint32_t nonce_prefix;
    uint32_t clock_domain;
    uint16_t domain;
    uint16_t source;
    uint16_t destination;
    uint16_t source_endpoint;
    uint16_t destination_endpoint;
    uint16_t max_record;
    uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE];
    uint8_t kind;
    uint8_t traffic_class;
    uint8_t scope;
    bool require_stamp;
} xlink_security_direction_t;

/** \brief Zero-initialized TX association. Members are private. */
typedef struct {
    const xlink_security_direction_t* direction;
    xlink_security_counter_t* counter;
    bool calling;
} xlink_security_tx_t;

/** \brief Zero-initialized RX association with an independent replay window
 * for one installed direction. Members are private. The single executor
 * serializes ingress, policy, rebind and teardown.
 */
typedef struct {
    const xlink_security_direction_t* direction;
    uint64_t floor;
    uint64_t high;
    uint64_t seen;
    uint8_t width;
    bool enabled;
    bool calling;
} xlink_security_rx_t;

/** \brief Authenticated evidence, borrowed through the delivery callback.
 * scope distinguishes direct-hop evidence from original endpoint evidence.
 * A zero stamp epoch indicates absence. A present stamp uses clock_domain.
 */
typedef struct {
    xlink_protected_stamp_t stamp;
    uint64_t counter;
    uint32_t subject;
    uint32_t association;
    uint32_t clock_domain;
    uint8_t scope;
} xlink_security_evidence_t;

/** \brief Authorize or copy the borrowed logical record. The authenticated
 * counter is consumed before invocation, including when this call returns BUSY.
 * The handler must not reenter either session using the same scratch.
 */
typedef xlink_status_t (*xlink_security_accept_fn)(
    void* context, const xlink_canonical_record_t* record,
    const xlink_security_evidence_t* evidence);

/** \brief Attach to a durable allocator. Discard any earlier volatile lease
 * at restart. A reserve failure fences this counter until product recovery.
 */
xlink_status_t
xlink_security_counter_init(xlink_security_counter_t* counter,
                            const xlink_security_counter_config_t* config);

/** \brief Open TX with the actual-key and prefix-matching allocator. No
 * counter is issued during initialization.
 */
xlink_status_t
xlink_security_tx_init(xlink_security_tx_t* tx,
                       const xlink_security_direction_t* direction,
                       xlink_security_counter_t* counter);

/** \brief Protect a complete Canonical record into disjoint caller storage.
 * Optional stamp carries the original source reading and must retain it on
 * retry. On success, written counts the complete protected envelope.
 * Issued counters are never refunded. After staging clear bytes, failure
 * wipes the output region touched by the operation.
 */
xlink_status_t xlink_security_seal(xlink_security_tx_t* tx,
                                   const uint8_t* plain, size_t plain_size,
                                   const xlink_protected_stamp_t* stamp,
                                   uint8_t* out, size_t capacity,
                                   size_t* written);

/** \brief Close TX. A caller may retain the shared allocator separately. */
xlink_status_t xlink_security_tx_close(xlink_security_tx_t* tx);

/** \brief Configure a closed receiver with a replay width in [1,64]. */
xlink_status_t
xlink_security_rx_init(xlink_security_rx_t* rx,
                       const xlink_security_direction_t* direction,
                       uint8_t replay_width);

/** \brief Open once with a trusted inclusive counter floor. Use zero only
 * for a proved fresh key/nonce direction. Following any restart, obtain an
 * authenticated floor above all possible previously accepted counters before
 * calling. A security session cannot derive that proof from an input packet.
 */
xlink_status_t xlink_security_rx_enable(xlink_security_rx_t* rx,
                                        uint64_t trusted_floor);

/** \brief Check wire geometry, authenticate, verify the binding, then consume
 * the replay counter and call accept. Disposable workspace must be disjoint
 * from the input and all configuration. Once touched it is wiped after the
 * callback or a failure. Pre-authentication replay rejection confers no
 * receipt or delivery evidence. The callback supplies the admission result.
 */
xlink_status_t xlink_security_open(xlink_security_rx_t* rx, const uint8_t* wire,
                                   size_t size, uint8_t* scratch,
                                   size_t capacity,
                                   xlink_security_accept_fn accept,
                                   void* context);

/** \brief Close and clear the volatile replay state. Reinitializing the same
 * key domain requires a new trusted recovery floor.
 */
xlink_status_t xlink_security_rx_close(xlink_security_rx_t* rx);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_SECURITY_SESSION_H */
