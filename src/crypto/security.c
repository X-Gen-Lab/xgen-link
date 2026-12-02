/**
 * \file            security.c
 * \brief           Endpoint-owned AEAD associations and bounded replay state
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink/security.h"

#include "../codec/wire_internal.h"
#include <string.h>

/* Keep failed or retired plaintext inaccessible even under optimization. */
static void erase(uint8_t* data, size_t count) {
    volatile uint8_t* p = data;
    while (count != 0U) {
        *p++ = 0U;
        --count;
    }
}

/** \brief           Admit only concrete local or remote association endpoints.
 */
static bool unicast(uint16_t address) {
    return address != 0U && address <= XLINK_UNICAST_MAX;
}

/** \brief           Compare both nonce directions when reserving a key domain.
 */
static bool uses_domain(const xlink_security_peer_t* peer, uint32_t key,
                        uint32_t prefix) {
    return (peer->tx_key == key && peer->tx_prefix == prefix) ||
           (peer->rx_key == key && peer->rx_prefix == prefix);
}

typedef struct {
    const void* address;
    size_t size;
} storage_span_t;

/** \brief           Verify writable storage is separate from all borrowed
 * tables. */
static bool storage_is_disjoint(const xlink_security_t* ctx,
                                const xlink_security_config_t* cfg) {
    const storage_span_t spans[] = {
        {ctx, sizeof(*ctx)},
        {cfg->state, cfg->peer_count * sizeof(*cfg->state)},
        {cfg->tx_storage, cfg->tx_size},
        {cfg->rx_storage, cfg->rx_size},
        {cfg, sizeof(*cfg)},
        {cfg->peers, cfg->peer_count * sizeof(*cfg->peers)},
        {cfg->ops, sizeof(*cfg->ops)},
    };
    const size_t count = sizeof(spans) / sizeof(spans[0]);
    for (size_t i = 0; i < count; ++i) {
        uintptr_t start = (uintptr_t)spans[i].address;
        if (spans[i].size - 1U > UINTPTR_MAX - start) {
            return false;
        }
        for (size_t j = 0; j < i && j < 4U; ++j) {
            uintptr_t other = (uintptr_t)spans[j].address;
            if (start >= other ? start - other < spans[j].size
                               : other - start < spans[i].size) {
                return false;
            }
        }
    }
    return true;
}

xlink_status_t xlink_security_init(xlink_security_t* security,
                                   const xlink_security_config_t* config) {
    if (security == NULL || config == NULL || config->ops == NULL ||
        config->ops->seal == NULL || config->ops->open == NULL ||
        !unicast(config->node) || config->session == 0U ||
        config->peer_count == 0U || config->peers == NULL ||
        config->state == NULL ||
        config->peer_count > SIZE_MAX / sizeof(*config->state) ||
        config->peer_count > SIZE_MAX / sizeof(*config->peers) ||
        config->tx_storage == NULL || config->rx_storage == NULL ||
        config->tx_size < XLINK_WIRE_HEADER_SIZE + XLINK_SECURITY_TLV_SIZE +
                              XLINK_AEAD_TAG_SIZE ||
        config->rx_size < XLINK_WIRE_HEADER_SIZE + XLINK_SECURITY_TLV_SIZE ||
        !storage_is_disjoint(security, config)) {
        return XLINK_INVALID;
    }
    if (security->config.ops != NULL) {
        return XLINK_BUSY;
    }
    for (size_t i = 0; i < config->peer_count; ++i) {
        const xlink_security_peer_t* p = &config->peers[i];
        if (!unicast(p->node) || p->node == config->node || p->session == 0U ||
            (p->tx_key == p->rx_key && p->tx_prefix == p->rx_prefix)) {
            return XLINK_INVALID;
        }
        for (size_t j = 0; j < i; ++j) {
            const xlink_security_peer_t* other = &config->peers[j];
            if (other->node == p->node ||
                uses_domain(other, p->tx_key, p->tx_prefix) ||
                uses_domain(other, p->rx_key, p->rx_prefix)) {
                return XLINK_INVALID;
            }
        }
    }
    for (size_t i = 0; i < config->peer_count; ++i) {
        config->state[i] =
            (xlink_security_state_t){.tx_next = config->peers[i].first_tx};
    }
    security->config = *config;
    return XLINK_OK;
}

void xlink_security_deinit(xlink_security_t* security) {
    if (security == NULL || security->config.ops == NULL) {
        return;
    }
    xlink_security_config_t* cfg = &security->config;
    erase(cfg->tx_storage, cfg->tx_size);
    erase(cfg->rx_storage, cfg->rx_size);
    erase((uint8_t*)cfg->state, cfg->peer_count * sizeof(*cfg->state));
    security->config = (xlink_security_config_t){0};
}

/** \brief           Map a trusted remote node ID to its private direction
 * state. */
static size_t find_peer(const xlink_security_config_t* cfg, uint16_t node) {
    for (size_t i = 0; i < cfg->peer_count; ++i) {
        if (cfg->peers[i].node == node) {
            return i;
        }
    }
    return cfg->peer_count;
}

/** \brief           Construct the RFC 8439 nonce from the provisioned prefix
 * and counter. */
static void make_nonce(uint8_t nonce[XLINK_NONCE_SIZE], uint32_t prefix,
                       uint64_t counter) {
    xlink_put32(nonce, prefix);
    xlink_put32(nonce + 4U, (uint32_t)counter);
    xlink_put32(nonce + 8U, (uint32_t)(counter >> 32U));
}

xlink_status_t xlink_security_seal(void* security, const xlink_msg_t* plain,
                                   xlink_msg_t* sealed) {
    xlink_security_t* ctx = security;
    if (ctx == NULL || ctx->config.ops == NULL || plain == NULL ||
        sealed == NULL) {
        return XLINK_INVALID;
    }
    const xlink_security_config_t* cfg = &ctx->config;
    size_t idx = find_peer(cfg, plain->destination);
    if (plain->source != cfg->node || plain->session != cfg->session ||
        idx == cfg->peer_count) {
        return XLINK_DENIED;
    }
    xlink_msg_t m = *plain;
    m.flags &= (uint8_t)~XLINK_F_SECURE;
    size_t bytes;
    xlink_status_t status = xlink_wire_measure(&m, &bytes);
    if (status != XLINK_OK) {
        return status;
    }
    size_t header =
        XLINK_WIRE_HEADER_SIZE + m.extensions_len + XLINK_SECURITY_TLV_SIZE;
    if (header > UINT8_MAX ||
        m.payload_len > UINT16_MAX - XLINK_AEAD_TAG_SIZE ||
        header > cfg->tx_size || cfg->tx_size - header < XLINK_AEAD_TAG_SIZE ||
        m.payload_len > cfg->tx_size - header - XLINK_AEAD_TAG_SIZE ||
        bytes > SIZE_MAX - (XLINK_SECURITY_TLV_SIZE + XLINK_AEAD_TAG_SIZE)) {
        return XLINK_NO_SPACE;
    }
    xlink_security_state_t* state = &cfg->state[idx];
    if (state->tx_exhausted) {
        return XLINK_EXHAUSTED;
    }
    const xlink_security_peer_t* p = &cfg->peers[idx];
    const uint64_t counter = state->tx_next;
    uint8_t nonce[XLINK_NONCE_SIZE];
    make_nonce(nonce, p->tx_prefix, counter);
    uint8_t* ext = cfg->tx_storage + XLINK_WIRE_HEADER_SIZE;
    if (m.extensions_len != 0U) {
        memcpy(ext, m.extensions, m.extensions_len);
    }
    uint8_t* sec = ext + m.extensions_len;
    sec[0] = XLINK_EXT_SECURITY;
    sec[1] = XLINK_SECURITY_TLV_SIZE - 2U;
    xlink_put32(sec + 2U, p->tx_key);
    memcpy(sec + 6U, nonce + 4U, 8U);
    m.flags |= XLINK_F_SECURE;
    m.extensions = ext;
    m.extensions_len += XLINK_SECURITY_TLV_SIZE;
    uint8_t* cipher = cfg->tx_storage + header;
    m.payload = cipher;
    m.payload_len += XLINK_AEAD_TAG_SIZE;
    xlink_wire_header(&m, 0U, cfg->tx_storage);

    /* The primitive may use a nonce even if its provider reports failure. */
    if (counter == UINT64_MAX) {
        state->tx_exhausted = true;
    } else {
        ++state->tx_next;
    }
    status = cfg->ops->seal(cfg->provider, p->tx_key, nonce, cfg->tx_storage,
                            header, plain->payload, plain->payload_len, cipher,
                            cipher + plain->payload_len);
    if (status == XLINK_OK) {
        *sealed = m;
    }
    return status;
}

/** \brief           Test a counter without changing the current replay window.
 */
static bool replayed(const xlink_security_state_t* state, uint64_t counter) {
    if (state->rx_seen == 0U || counter > state->rx_high) {
        return false;
    }
    uint64_t delta = state->rx_high - counter;
    return delta >= 64U || (state->rx_seen & (UINT64_C(1) << delta)) != 0U;
}

/** \brief           Slide or mark the window only after successful
 * verification. */
static void accept_counter(xlink_security_state_t* state, uint64_t counter) {
    if (state->rx_seen == 0U) {
        state->rx_high = counter;
        state->rx_seen = 1U;
    } else if (counter > state->rx_high) {
        uint64_t delta = counter - state->rx_high;
        state->rx_seen = delta >= 64U ? 1U : (state->rx_seen << delta) | 1U;
        state->rx_high = counter;
    } else {
        state->rx_seen |= UINT64_C(1) << (state->rx_high - counter);
    }
}

xlink_status_t xlink_security_open(void* security, const xlink_msg_t* sealed,
                                   xlink_msg_t* plain) {
    xlink_security_t* ctx = security;
    if (ctx == NULL || ctx->config.ops == NULL || sealed == NULL ||
        plain == NULL) {
        return XLINK_INVALID;
    }
    const xlink_security_config_t* cfg = &ctx->config;
    if (sealed->destination != cfg->node ||
        (sealed->flags & XLINK_F_SECURE) == 0U) {
        return XLINK_DENIED;
    }
    size_t bytes;
    xlink_status_t status = xlink_wire_measure(sealed, &bytes);
    if (status != XLINK_OK) {
        return status;
    }
    size_t idx = find_peer(cfg, sealed->source);
    if (idx == cfg->peer_count) {
        return XLINK_DENIED;
    }
    const xlink_security_peer_t* p = &cfg->peers[idx];
    size_t ext_offset = sealed->extensions_len - XLINK_SECURITY_TLV_SIZE;
    const uint8_t* sec = sealed->extensions + ext_offset;
    if (p->session != sealed->session || p->rx_key != xlink_get32(sec + 2U)) {
        return XLINK_DENIED;
    }
    uint64_t counter = (uint64_t)xlink_get32(sec + 6U) |
                       ((uint64_t)xlink_get32(sec + 10U) << 32U);
    xlink_security_state_t* state = &cfg->state[idx];
    if (counter < p->rx_floor || replayed(state, counter)) {
        return XLINK_DUPLICATE;
    }
    size_t header = XLINK_WIRE_HEADER_SIZE + sealed->extensions_len;
    size_t length = sealed->payload_len - XLINK_AEAD_TAG_SIZE;
    if (header > cfg->rx_size || length > cfg->rx_size - header) {
        return XLINK_NO_SPACE;
    }
    uint8_t nonce[XLINK_NONCE_SIZE];
    make_nonce(nonce, p->rx_prefix, counter);
    xlink_wire_header(sealed, 0U, cfg->rx_storage);
    uint8_t* result = cfg->rx_storage + header;
    status = cfg->ops->open(cfg->provider, p->rx_key, nonce, cfg->rx_storage,
                            header, sealed->payload, length,
                            sealed->payload + length, result);
    if (status != XLINK_OK) {
        erase(result, length);
        return status;
    }
    accept_counter(state, counter);
    *plain = *sealed;
    plain->extensions = cfg->rx_storage + XLINK_WIRE_HEADER_SIZE;
    plain->extensions_len = (uint8_t)ext_offset;
    plain->payload = result;
    plain->payload_len = (uint16_t)length;
    return XLINK_OK;
}
