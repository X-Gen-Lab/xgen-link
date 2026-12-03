/**
 * \file            security.h
 * \brief           Provisioned unicast AEAD transforms and replay admission
 * \author          X-Gen Lab
 */
#ifndef XLINK_SECURITY_H
#define XLINK_SECURITY_H

#include "xlink/config.h"
#include "xlink/wire.h"

#ifdef __cplusplus
extern "C" {
#endif

#if XLINK_HAS_SECURITY

/** \brief           Bytes in prefix32 and counter64 for RFC 8439. */
#define XLINK_NONCE_SIZE 12U

/**
 * \brief           Synchronous ChaCha20-Poly1305 provider, RFC 8439
 * \details         Key IDs select 256-bit keys in the provider. All byte spans
 *                  are borrowed until the callback returns. A failed open must
 *                  never deliver output to a consumer. Callbacks may not
 *                  reenter the owning runtime.
 */
typedef struct {
    xlink_status_t (*seal)(const void* provider, uint32_t key,
                           const uint8_t nonce[XLINK_NONCE_SIZE],
                           const uint8_t* aad, size_t aad_len,
                           const uint8_t* in, size_t len, uint8_t* cipher,
                           uint8_t tag[XLINK_AEAD_TAG_SIZE]);
    xlink_status_t (*open)(const void* provider, uint32_t key,
                           const uint8_t nonce[XLINK_NONCE_SIZE],
                           const uint8_t* aad, size_t aad_len,
                           const uint8_t* cipher, size_t len,
                           const uint8_t tag[XLINK_AEAD_TAG_SIZE],
                           uint8_t* plain);
} xlink_aead_ops_t;

/**
 * \brief           Immutable, trusted, directional association provisioning
 * \details         Remote node and session bind identity. Each combination of
 *                  actual key and nonce prefix must be provisioned uniquely
 *                  across directions, runtime instances and restarts. first_tx
 *                  and rx_floor are inclusive 64-bit counter lower bounds.
 */
typedef struct {
    uint16_t node;
    uint32_t session;
    uint32_t tx_key;
    uint32_t rx_key;
    uint32_t tx_prefix;
    uint32_t rx_prefix;
    uint64_t first_tx;
    uint64_t rx_floor;
} xlink_security_peer_t;

/** \brief           Caller-allocated per-association state owned by security.
 */
typedef struct {
    uint64_t tx_next;
    uint64_t rx_high;
    uint64_t rx_seen;
    bool tx_exhausted;
} xlink_security_state_t;

/**
 * \brief           Static storage and key bindings for a single local endpoint
 * \details         Arrays peers and state have peer_count elements. TX scratch
 *                  must hold the complete sealed packet excluding CRC. RX
 *                  scratch holds its complete header and plaintext. All
 *                  mutable storage is exclusive, disjoint and address-stable.
 */
typedef struct {
    uint16_t node;
    uint32_t session;
    const xlink_security_peer_t* peers;
    size_t peer_count;
    xlink_security_state_t* state;
    uint8_t* tx_storage;
    size_t tx_size;
    uint8_t* rx_storage;
    size_t rx_size;
    const xlink_aead_ops_t* ops;
    const void* provider;
} xlink_security_config_t;

/** \brief           Zero-initialize once. Access through the serialized API. */
typedef struct {
    xlink_security_config_t config;
} xlink_security_t;

/**
 * \brief           Bind a zero-initialized context to explicitly trusted peers
 * \details         Config is copied. Its referenced objects are borrowed until
 *                  deinit. Failure leaves storage and prior state intact.
 *                  The product supplies fresh keys/prefixes or durable counter
 *                  bounds before every initialization with reused key material.
 * \param[in,out]   security: Zero-initialized, inactive storage.
 * \param[in]       config: Trusted local identity and borrowed resources.
 * \return          OK, INVALID on invalid storage or provisioning, BUSY
 *                  if the context is already active.
 */
xlink_status_t xlink_security_init(xlink_security_t* security,
                                   const xlink_security_config_t* config);

/**
 * \brief           End all borrows and erase workspaces and live replay state
 * \details         The owner drains callbacks and consumes the last output
 *                  before calling. Provisioned key material stays with its
 *                  provider, which owns retirement and persistence.
 * \param[in,out]   security: Quiescent context, or NULL.
 */
void xlink_security_deinit(xlink_security_t* security);

/**
 * \brief           Seal one unicast message under its outgoing association
 * \details         Input spans must be disjoint from TX scratch. Only success
 *                  writes the output view, which borrows TX scratch until the
 *                  next seal or deinit. Each provider attempt consumes a new
 *                  counter, including a failed attempt. Use this as a node's
 *                  outbound runtime transform.
 * \param[in,out]   security: Active xlink_security_t.
 * \param[in]       plain: Application packet under the local session.
 * \param[out]      sealed: Authenticated header, ciphertext and tag.
 * \return          OK, validation error, DENIED, NO_SPACE, EXHAUSTED
 *                  or the underlying provider error.
 */
xlink_status_t xlink_security_seal(void* security, const xlink_msg_t* plain,
                                   xlink_msg_t* sealed);

/**
 * \brief           Authenticate one complete local unicast before delivery
 * \details         Input spans must be disjoint from RX scratch. Only success
 *                  commits the replay window and writes the plaintext view. It
 *                  retains XLINK_F_SECURE for admission policy, borrows RX
 *                  scratch until the next open or deinit, and carries the
 *                  original application TLVs. Use as the inbound transform.
 * \param[in,out]   security: Active xlink_security_t.
 * \param[in]       sealed: Locally addressed packet with security metadata.
 * \param[out]      plain: Authenticated plaintext delivered on success.
 * \return          OK, validation error, DUPLICATE, DENIED, NO_SPACE or
 *                  the underlying provider error.
 */
xlink_status_t xlink_security_open(void* security, const xlink_msg_t* sealed,
                                   xlink_msg_t* plain);

#if XLINK_HAS_OPENSSL
/** \brief           One immutable software key for the optional host provider.
 */
typedef struct {
    uint32_t id;
    uint8_t bytes[32];
} xlink_openssl_key_t;

/** \brief           Explicit key-ID mapping borrowed by the OpenSSL provider.
 */
typedef struct {
    const xlink_openssl_key_t* keys;
    size_t count;
} xlink_openssl_keyring_t;

/**
 * \brief           OpenSSL EVP implementation of the RFC 8439 primitive
 * \details         Link the optional OpenSSL backend. Supply an immutable
 *                  xlink_openssl_keyring_t as provider context. EVP allocates
 *                  and frees its host cipher context for each transform.
 */
extern const xlink_aead_ops_t xlink_openssl_chacha20_poly1305;
#endif /* XLINK_HAS_OPENSSL */
#endif /* XLINK_HAS_SECURITY */

#ifdef __cplusplus
}
#endif
#endif /* XLINK_SECURITY_H */
