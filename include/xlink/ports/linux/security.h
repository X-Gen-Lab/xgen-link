/**
 * \file            security.h
 * \brief           OpenSSL AEAD and durable Linux counter reservation
 * \author          X-Gen Lab
 */
#ifndef XLINK_PORTS_LINUX_SECURITY_H
#define XLINK_PORTS_LINUX_SECURITY_H

#include <xlink/security/session.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Exclusive OpenSSL ChaCha20-Poly1305 provider. Zero-initialize
 * before init. One owner serializes every call. Members are private.
 */
typedef struct {
    void* sealer;
    void* opener;
    uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE];
} xlink_linux_aead_t;

/** \brief Initialize both directions from a 32-byte actual key. key_namespace
 * receives the first 16 bytes of SHA-256 of that key for the session's nonce
 * allocator. Key material stays borrowed during initialization only. Failure
 * preserves the output and leaves the provider closed.
 */
xlink_status_t
xlink_linux_aead_init(xlink_linux_aead_t* provider, const uint8_t key[32],
                      uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE]);

/** \brief Stop after the owner has returned from its last synchronous use.
 * Clears the crypto contexts, releases them and leaves a closed provider.
 */
void xlink_linux_aead_close(xlink_linux_aead_t* provider);

/** \brief OpenSSL ChaCha20-Poly1305 operations. Pass an initialized
 * xlink_linux_aead_t as the key context. Input and output may coincide
 * exactly. Authentication failure returns DENIED and clears the output span.
 */
extern const xlink_security_aead_t xlink_linux_aead_ops;

/** \brief Provision a fresh actual-key namespace and prefix at a trusted
 * exclusive counter bound. directory_fd must refer to a private directory
 * owned by the process's effective UID. For a previously provisioned
 * key/prefix, the product must retire all prior issuers and supply a bound
 * at least as high as the exclusive upper bound of every prior reservation.
 * This includes unused counters still held under any issued lease. An
 * existing entry returns DUPLICATE. Bind all same-host issuers of this
 * namespace to the same directory on a local durable file system. Protect
 * this directory from deletion, modification and rollback.
 */
xlink_status_t xlink_linux_counter_provision(
    int directory_fd, const uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE],
    uint32_t prefix, uint64_t initial_bound);

/** \brief Atomically reserve count counters and report their first value
 * after file and directory fsync. context is a pointer to the borrowed
 * directory descriptor from provision. Calls with separate threads/processes
 * serialize on that directory. Any failure preserves first. Missing records
 * require explicit provisioning. Ambiguous commits emit no usable range.
 */
xlink_status_t xlink_linux_counter_reserve(
    void* context, const uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE],
    uint32_t prefix, uint32_t count, uint64_t* first);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_LINUX_SECURITY_H */
