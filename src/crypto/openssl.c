/**
 * \file            openssl.c
 * \brief           RFC 8439 AEAD through the OpenSSL EVP provider
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink/security.h"

#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <string.h>

/** \brief           Reject missing or ambiguous key IDs in the host keyring. */
static const uint8_t* find_key(const xlink_openssl_keyring_t* ring,
                               uint32_t key) {
    const uint8_t* result = NULL;
    if (ring == NULL || ring->keys == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < ring->count; ++i) {
        if (ring->keys[i].id == key) {
            if (result != NULL) {
                return NULL;
            }
            result = ring->keys[i].bytes;
        }
    }
    return result;
}

/** \brief           Check byte spans before narrowing lengths for EVP. */
static bool valid_args(const uint8_t* nonce, const uint8_t* aad, size_t aad_len,
                       const uint8_t* input, size_t len, const uint8_t* output,
                       const uint8_t* tag) {
    return nonce != NULL && tag != NULL && (aad != NULL || aad_len == 0U) &&
           (len == 0U || (input != NULL && output != NULL)) &&
           aad_len <= INT_MAX && len <= INT_MAX;
}

/** \brief           Release the EVP context after completing one encryption
 * attempt. */
static xlink_status_t seal(const void* provider, uint32_t key,
                           const uint8_t nonce[XLINK_NONCE_SIZE],
                           const uint8_t* aad, size_t aad_len,
                           const uint8_t* plain, size_t len, uint8_t* cipher,
                           uint8_t tag[XLINK_AEAD_TAG_SIZE]) {
    if (!valid_args(nonce, aad, aad_len, plain, len, cipher, tag)) {
        return XLINK_INVALID;
    }
    const uint8_t* material = find_key(provider, key);
    if (material == NULL) {
        return XLINK_DENIED;
    }
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == NULL) {
        return XLINK_NO_SPACE;
    }
    int produced = 0;
    uint8_t final[EVP_MAX_BLOCK_LENGTH];
    bool success =
        EVP_EncryptInit_ex(ctx, EVP_chacha20_poly1305(), NULL, material,
                           nonce) == 1 &&
        (aad_len == 0U ||
         EVP_EncryptUpdate(ctx, NULL, &produced, aad, (int)aad_len) == 1) &&
        (len == 0U ||
         (EVP_EncryptUpdate(ctx, cipher, &produced, plain, (int)len) == 1 &&
          (size_t)produced == len)) &&
        EVP_EncryptFinal_ex(ctx, final, &produced) == 1 && produced == 0 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, XLINK_AEAD_TAG_SIZE,
                            tag) == 1;
    EVP_CIPHER_CTX_free(ctx);
    return success ? XLINK_OK : XLINK_IO;
}

/** \brief           Preserve provider failures and erase unverified plaintext.
 */
static xlink_status_t open_packet(const void* provider, uint32_t key,
                                  const uint8_t nonce[XLINK_NONCE_SIZE],
                                  const uint8_t* aad, size_t aad_len,
                                  const uint8_t* cipher, size_t len,
                                  const uint8_t tag[XLINK_AEAD_TAG_SIZE],
                                  uint8_t* plain) {
    if (!valid_args(nonce, aad, aad_len, cipher, len, plain, tag)) {
        return XLINK_INVALID;
    }
    const uint8_t* material = find_key(provider, key);
    if (material == NULL) {
        return XLINK_DENIED;
    }
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (ctx == NULL) {
        return XLINK_NO_SPACE;
    }
    int produced = 0;
    uint8_t final[EVP_MAX_BLOCK_LENGTH];
    uint8_t expected[XLINK_AEAD_TAG_SIZE];
    memcpy(expected, tag, sizeof(expected));
    xlink_status_t status = XLINK_IO;
    if (EVP_DecryptInit_ex(ctx, EVP_chacha20_poly1305(), NULL, material,
                           nonce) == 1 &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, XLINK_AEAD_TAG_SIZE,
                            expected) == 1 &&
        (aad_len == 0U ||
         EVP_DecryptUpdate(ctx, NULL, &produced, aad, (int)aad_len) == 1) &&
        (len == 0U ||
         (EVP_DecryptUpdate(ctx, plain, &produced, cipher, (int)len) == 1 &&
          (size_t)produced == len))) {
        status =
            EVP_DecryptFinal_ex(ctx, final, &produced) == 1 && produced == 0
                ? XLINK_OK
                : XLINK_DENIED;
    }
    EVP_CIPHER_CTX_free(ctx);
    if (status != XLINK_OK && len != 0U) {
        OPENSSL_cleanse(plain, len);
    }
    return status;
}

const xlink_aead_ops_t xlink_openssl_chacha20_poly1305 = {
    .seal = seal,
    .open = open_packet,
};
