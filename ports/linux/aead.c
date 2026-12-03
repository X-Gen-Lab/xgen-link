/**
 * \file            aead.c
 * \brief           Synchronous Linux ChaCha20-Poly1305 provider
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/ports/linux/security.h>

#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <string.h>

static void destroy(EVP_CIPHER_CTX* context) {
    if (context) {
        EVP_CIPHER_CTX_reset(context);
        EVP_CIPHER_CTX_free(context);
    }
}

xlink_status_t
xlink_linux_aead_init(xlink_linux_aead_t* provider, const uint8_t key[32],
                      uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE]) {
    if (!provider || !key || !key_namespace) {
        return XLINK_INVALID;
    }
    if (provider->sealer || provider->opener) {
        return XLINK_BUSY;
    }

    uint8_t digest[32];
    size_t digest_size;
    if (EVP_Q_digest(NULL, "SHA256", NULL, key, 32, digest, &digest_size) !=
            1 ||
        digest_size != sizeof(digest)) {
        OPENSSL_cleanse(digest, sizeof(digest));
        return XLINK_IO;
    }

    EVP_CIPHER_CTX* sealer = EVP_CIPHER_CTX_new();
    EVP_CIPHER_CTX* opener = EVP_CIPHER_CTX_new();
    const EVP_CIPHER* cipher = EVP_chacha20_poly1305();
    if (!sealer || !opener ||
        EVP_EncryptInit_ex2(sealer, cipher, key, NULL, NULL) != 1 ||
        EVP_DecryptInit_ex2(opener, cipher, key, NULL, NULL) != 1) {
        destroy(sealer);
        destroy(opener);
        OPENSSL_cleanse(digest, sizeof(digest));
        return XLINK_IO;
    }
    provider->sealer = sealer;
    provider->opener = opener;
    memcpy(provider->key_namespace, digest, XLINK_SECURITY_KEY_ID_SIZE);
    memcpy(key_namespace, digest, XLINK_SECURITY_KEY_ID_SIZE);
    OPENSSL_cleanse(digest, sizeof(digest));
    return XLINK_OK;
}

void xlink_linux_aead_close(xlink_linux_aead_t* provider) {
    if (provider) {
        destroy(provider->sealer);
        destroy(provider->opener);
        *provider = (xlink_linux_aead_t){0};
    }
}

static bool valid(const uint8_t* nonce, const uint8_t* aad, size_t aad_size,
                  const uint8_t* extra_aad, size_t extra_size,
                  const uint8_t* in, size_t size, const uint8_t* out,
                  const uint8_t* tag) {
    return nonce && tag && (aad || !aad_size) && (extra_aad || !extra_size) &&
           ((in && out) || !size) && aad_size <= INT_MAX &&
           extra_size <= INT_MAX && size <= INT_MAX;
}

static bool seal_bytes(EVP_CIPHER_CTX* cipher, const uint8_t nonce[12],
                       const uint8_t* aad, size_t aad_size,
                       const uint8_t* extra_aad, size_t extra_size,
                       const uint8_t* clear, size_t size, uint8_t* encrypted,
                       uint8_t tag[16]) {
    int done;
    uint8_t end[EVP_MAX_BLOCK_LENGTH];
    bool sealed =
        EVP_EncryptInit_ex2(cipher, NULL, NULL, nonce, NULL) == 1 &&
        (!aad_size ||
         EVP_EncryptUpdate(cipher, NULL, &done, aad, (int)aad_size) == 1) &&
        (!extra_size || EVP_EncryptUpdate(cipher, NULL, &done, extra_aad,
                                          (int)extra_size) == 1) &&
        (!size ||
         (EVP_EncryptUpdate(cipher, encrypted, &done, clear, (int)size) == 1 &&
          (size_t)done == size)) &&
        EVP_EncryptFinal_ex(cipher, end, &done) == 1 && done == 0 &&
        EVP_CIPHER_CTX_ctrl(cipher, EVP_CTRL_AEAD_GET_TAG, 16, tag) == 1;
    OPENSSL_cleanse(end, sizeof(end));
    return sealed;
}

static xlink_status_t seal(void* context, const uint8_t nonce[12],
                           const uint8_t* aad, size_t aad_size,
                           const uint8_t* extra_aad, size_t extra_size,
                           const uint8_t* clear, size_t size,
                           uint8_t* encrypted, uint8_t tag[16]) {
    const xlink_linux_aead_t* provider = context;
    if (!provider || !provider->sealer ||
        !valid(nonce, aad, aad_size, extra_aad, extra_size, clear, size,
               encrypted, tag)) {
        return XLINK_INVALID;
    }
    if (seal_bytes(provider->sealer, nonce, aad, aad_size, extra_aad,
                   extra_size, clear, size, encrypted, tag)) {
        return XLINK_OK;
    }

    if (size) {
        OPENSSL_cleanse(encrypted, size);
    }
    OPENSSL_cleanse(tag, 16);
    return XLINK_IO;
}

static xlink_status_t open_record(void* context, const uint8_t nonce[12],
                                  const uint8_t* aad, size_t aad_size,
                                  const uint8_t* extra_aad, size_t extra_size,
                                  const uint8_t* encrypted, size_t size,
                                  uint8_t* clear, const uint8_t tag[16]) {
    const xlink_linux_aead_t* provider = context;
    if (!provider || !provider->opener ||
        !valid(nonce, aad, aad_size, extra_aad, extra_size, encrypted, size,
               clear, tag)) {
        return XLINK_INVALID;
    }

    EVP_CIPHER_CTX* cipher = provider->opener;
    int done;
    xlink_status_t status = XLINK_IO;
    if (EVP_DecryptInit_ex2(cipher, NULL, NULL, nonce, NULL) == 1 &&
        (!aad_size ||
         EVP_DecryptUpdate(cipher, NULL, &done, aad, (int)aad_size) == 1) &&
        (!extra_size || EVP_DecryptUpdate(cipher, NULL, &done, extra_aad,
                                          (int)extra_size) == 1) &&
        (!size ||
         (EVP_DecryptUpdate(cipher, clear, &done, encrypted, (int)size) == 1 &&
          (size_t)done == size)) &&
        EVP_CIPHER_CTX_ctrl(cipher, EVP_CTRL_AEAD_SET_TAG, 16, (void*)tag) ==
            1) {
        uint8_t end[EVP_MAX_BLOCK_LENGTH];
        int verified = EVP_DecryptFinal_ex(cipher, end, &done);
        OPENSSL_cleanse(end, sizeof(end));
        if (verified == 1 && done == 0) {
            return XLINK_OK;
        }
        if (verified == 0) {
            status = XLINK_DENIED;
        }
    }
    if (size) {
        OPENSSL_cleanse(clear, size);
    }
    return status;
}

static const uint8_t* key_namespace(void* context) {
    const xlink_linux_aead_t* provider = context;
    return provider && provider->sealer && provider->opener
               ? provider->key_namespace
               : NULL;
}

const xlink_security_aead_t xlink_linux_aead_ops = {
    .key_namespace = key_namespace, .seal = seal, .open = open_record};
