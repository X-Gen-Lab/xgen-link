/**
 * \file            image_openssl.c
 * \brief           Streaming SHA-256 and Ed25519 verification of staged images
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/services.h>

#include "../codec/bytes.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <string.h>

#define IMAGE_MANIFEST_SIZE 48U
#define IMAGE_TRAILER_SIZE  112U

xlink_status_t xlink_image_verify_ed25519(
    xlink_status_t (*read)(void* context, uint32_t offset, uint8_t* output,
                           size_t size),
    void* context, uint32_t image_size, const uint8_t public_key[32],
    uint32_t target, uint32_t minimum_version) {
    if (read == NULL || public_key == NULL ||
        image_size <= IMAGE_TRAILER_SIZE) {
        return XLINK_INVALID;
    }
    uint32_t payload = image_size - IMAGE_TRAILER_SIZE;
    uint8_t trailer[IMAGE_TRAILER_SIZE];
    xlink_status_t err = read(context, payload, trailer, sizeof(trailer));
    if (err != XLINK_OK) {
        return err;
    }
    if (memcmp(trailer, "XLI1", 4U) != 0 ||
        xlink_get32(trailer + 12) != payload) {
        return XLINK_CORRUPT;
    }
    if (xlink_get32(trailer + 4) != target ||
        xlink_get32(trailer + 8) < minimum_version) {
        return XLINK_DENIED;
    }

    EVP_PKEY* key =
        EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, public_key, 32U);
    EVP_MD_CTX* md = EVP_MD_CTX_new();
    if (key == NULL || md == NULL ||
        EVP_DigestVerifyInit(md, NULL, NULL, NULL, key) != 1) {
        err = XLINK_IO;
    } else {
        int valid = EVP_DigestVerify(md, trailer + IMAGE_MANIFEST_SIZE, 64U,
                                     trailer, IMAGE_MANIFEST_SIZE);
        err = valid == 1 ? XLINK_OK : (valid == 0 ? XLINK_DENIED : XLINK_IO);
    }
    EVP_PKEY_free(key);
    if (err == XLINK_OK && (EVP_MD_CTX_reset(md) != 1 ||
                            EVP_DigestInit_ex(md, EVP_sha256(), NULL) != 1)) {
        err = XLINK_IO;
    }
    uint8_t block[256];
    for (uint32_t offset = 0; err == XLINK_OK && offset < payload;) {
        uint32_t remaining = payload - offset;
        size_t bytes =
            remaining < sizeof(block) ? (size_t)remaining : sizeof(block);
        err = read(context, offset, block, bytes);
        if (err == XLINK_OK && EVP_DigestUpdate(md, block, bytes) != 1) {
            err = XLINK_IO;
        }
        offset += (uint32_t)bytes;
    }
    if (err == XLINK_OK) {
        uint8_t digest[32];
        unsigned length = 0;
        if (EVP_DigestFinal_ex(md, digest, &length) != 1 ||
            length != sizeof(digest)) {
            err = XLINK_IO;
        } else if (CRYPTO_memcmp(digest, trailer + 16, sizeof(digest)) != 0) {
            err = XLINK_CORRUPT;
        }
    }
    EVP_MD_CTX_free(md);
    return err;
}
