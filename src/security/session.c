/**
 * \file            session.c
 * \brief           Authenticate Canonical records with bounded replay state
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/security/session.h>

#include "../codec/bytes.h"
#include <string.h>

static bool key_valid(const uint8_t key[XLINK_SECURITY_KEY_ID_SIZE]) {
    for (unsigned i = 0; i < XLINK_SECURITY_KEY_ID_SIZE; ++i) {
        if (key[i]) {
            return true;
        }
    }
    return false;
}

static bool current_key(const xlink_security_direction_t* d) {
    const uint8_t* actual = d->aead->key_namespace(d->key_context);
    return actual &&
           !memcmp(actual, d->key_namespace, XLINK_SECURITY_KEY_ID_SIZE);
}

static bool direction_valid(const xlink_security_direction_t* d) {
    size_t plain;
    return d && d->aead && d->aead->key_namespace &&
           key_valid(d->key_namespace) && d->domain && d->source &&
           d->destination && d->source_endpoint && d->destination_endpoint &&
           d->source_generation && d->target_generation && d->subject &&
           d->association && d->traffic_class <= 3U &&
           (d->scope == XLINK_PROTECTED_HOP ||
            d->scope == XLINK_PROTECTED_END) &&
           (!d->require_stamp || d->clock_domain) &&
           xlink_canonical_size(d->kind, 0, &plain) == XLINK_OK &&
           plain + XLINK_PROTECTED_OVERHEAD +
                   (d->require_stamp ? XLINK_PROTECTED_STAMP_OVERHEAD : 0U) <=
               d->max_record;
}

static bool binding_matches(const xlink_security_direction_t* d,
                            const xlink_canonical_record_t* record) {
    return d->domain == record->domain && d->source == record->source &&
           d->destination == record->destination &&
           d->source_endpoint == record->source_endpoint &&
           d->destination_endpoint == record->destination_endpoint &&
           d->source_generation == record->source_generation &&
           d->target_generation == record->target_generation &&
           d->kind == record->kind && d->traffic_class == record->traffic_class;
}

static bool stamp_allowed(const xlink_security_direction_t* d, bool present) {
    return present ? d->clock_domain != 0U : !d->require_stamp;
}

static bool overlaps(const uint8_t* a, size_t a_size, const uint8_t* b,
                     size_t b_size) {
    uintptr_t p = (uintptr_t)a;
    uintptr_t q = (uintptr_t)b;
    return a_size && b_size && (p <= q ? q - p < a_size : p - q < b_size);
}

static void wipe(uint8_t* bytes, size_t size) {
    /* The caller may reuse this span immediately. A volatile store also
     * covers a provider that wrote plaintext before reporting a bad tag. */
    volatile uint8_t* p = bytes;
    while (size--) {
        *p++ = 0;
    }
}

static void nonce(uint8_t out[XLINK_SECURITY_NONCE_SIZE], uint32_t prefix,
                  uint64_t counter) {
    xlink_put32(out, prefix);
    xlink_put32(out + 4U, (uint32_t)counter);
    xlink_put32(out + 8U, (uint32_t)(counter >> 32U));
}

xlink_status_t
xlink_security_counter_init(xlink_security_counter_t* counter,
                            const xlink_security_counter_config_t* config) {
    if (!counter || !config || !config->reserve || !config->lease_size ||
        !key_valid(config->key_namespace)) {
        return XLINK_INVALID;
    }
    if (counter->config) {
        return XLINK_BUSY;
    }
    *counter = (xlink_security_counter_t){.config = config};
    return XLINK_OK;
}

static xlink_status_t take(xlink_security_counter_t* issuer, uint64_t* result) {
    if (issuer->failed) {
        return XLINK_DENIED;
    }
    if (issuer->reserving) {
        return XLINK_BUSY;
    }
    if (issuer->next == issuer->limit) {
        const xlink_security_counter_config_t* c = issuer->config;
        uint64_t first = UINT64_MAX;
        issuer->reserving = true;
        xlink_status_t status =
            c->reserve(c->context, c->key_namespace, c->nonce_prefix,
                       c->lease_size, &first);
        issuer->reserving = false;
        if (status != XLINK_OK) {
            issuer->failed = true;
            return status;
        }
        if (first < issuer->limit || c->lease_size > UINT64_MAX - first) {
            issuer->failed = true;
            return XLINK_DENIED;
        }
        issuer->next = first;
        issuer->limit = first + c->lease_size;
    }
    *result = issuer->next;
    ++issuer->next;
    return XLINK_OK;
}

xlink_status_t xlink_security_tx_init(xlink_security_tx_t* tx,
                                      const xlink_security_direction_t* d,
                                      xlink_security_counter_t* counter) {
    if (!tx || !direction_valid(d) || !d->aead->seal || !counter ||
        !counter->config) {
        return XLINK_INVALID;
    }
    if (tx->direction) {
        return XLINK_BUSY;
    }
    if (counter->failed || counter->config->nonce_prefix != d->nonce_prefix ||
        memcmp(counter->config->key_namespace, d->key_namespace,
               XLINK_SECURITY_KEY_ID_SIZE) ||
        !current_key(d)) {
        return XLINK_DENIED;
    }
    *tx = (xlink_security_tx_t){.direction = d, .counter = counter};
    return XLINK_OK;
}

static xlink_status_t seal(xlink_security_tx_t* tx, const uint8_t* plain,
                           size_t plain_size,
                           const xlink_protected_stamp_t* stamp, uint8_t* out,
                           size_t capacity, size_t* written) {
    const xlink_security_direction_t* d = tx->direction;
    if (!current_key(d)) {
        return XLINK_DENIED;
    }
    xlink_canonical_record_t record;
    xlink_status_t status = xlink_canonical_decode(plain, plain_size, &record);
    if (status != XLINK_OK) {
        return status;
    }
    if (!binding_matches(d, &record) || !stamp_allowed(d, stamp != NULL)) {
        return XLINK_DENIED;
    }
    uint64_t count;
    status = take(tx->counter, &count);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_protected_view_t view;
    status =
        xlink_protected_prepare(plain, plain_size, d->scope, d->association,
                                count, stamp, out, capacity, &view);
    if (status != XLINK_OK) {
        return status;
    }
    uint8_t n[XLINK_SECURITY_NONCE_SIZE];
    nonce(n, d->nonce_prefix, count);
    /* A large record can exceed PTRDIFF_MAX on small targets even though
     * the complete bounded span fits size_t. */
    uint8_t* text = out + ((uintptr_t)view.text - (uintptr_t)out);
    uint8_t* tag = text + view.text_size;
    bool hop = d->scope == XLINK_PROTECTED_HOP;
    status = d->aead->seal(d->key_context, n, view.aad, view.aad_size,
                           hop ? out : NULL, hop ? 1U : 0U, text,
                           view.text_size, text, tag);
    if (status == XLINK_OK) {
        status = xlink_protected_crc(out, view.hop.size);
    }
    if (status == XLINK_OK) {
        *written = view.hop.size;
    } else {
        wipe(out, view.hop.size);
    }
    return status;
}

xlink_status_t xlink_security_seal(xlink_security_tx_t* tx,
                                   const uint8_t* plain, size_t plain_size,
                                   const xlink_protected_stamp_t* stamp,
                                   uint8_t* out, size_t capacity,
                                   size_t* written) {
    if (!tx || !tx->direction || !plain || !plain_size || !out || !written ||
        (stamp && !stamp->epoch)) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    size_t overhead = XLINK_PROTECTED_OVERHEAD +
                      (stamp ? XLINK_PROTECTED_STAMP_OVERHEAD : 0U);
    size_t room = capacity < tx->direction->max_record
                      ? capacity
                      : tx->direction->max_record;
    if (room < overhead || plain_size > room - overhead) {
        return XLINK_NO_SPACE;
    }
    if (overlaps(plain, plain_size, out, plain_size + overhead)) {
        return XLINK_INVALID;
    }
    tx->calling = true;
    xlink_status_t status =
        seal(tx, plain, plain_size, stamp, out, room, written);
    tx->calling = false;
    return status;
}

xlink_status_t xlink_security_tx_close(xlink_security_tx_t* tx) {
    if (!tx || !tx->direction) {
        return XLINK_INVALID;
    }
    if (tx->calling) {
        return XLINK_BUSY;
    }
    *tx = (xlink_security_tx_t){0};
    return XLINK_OK;
}

xlink_status_t xlink_security_rx_init(xlink_security_rx_t* rx,
                                      const xlink_security_direction_t* d,
                                      uint8_t width) {
    if (!rx || !direction_valid(d) || !d->aead->open || !width || width > 64U) {
        return XLINK_INVALID;
    }
    if (rx->direction) {
        return XLINK_BUSY;
    }
    if (!current_key(d)) {
        return XLINK_DENIED;
    }
    *rx = (xlink_security_rx_t){.direction = d, .width = width};
    return XLINK_OK;
}

xlink_status_t xlink_security_rx_enable(xlink_security_rx_t* rx,
                                        uint64_t floor) {
    if (!rx || !rx->direction || floor == UINT64_MAX) {
        return XLINK_INVALID;
    }
    if (rx->calling || rx->enabled) {
        return XLINK_BUSY;
    }
    if (!current_key(rx->direction)) {
        return XLINK_DENIED;
    }
    rx->floor = floor;
    rx->enabled = true;
    return XLINK_OK;
}

static xlink_status_t can_receive(const xlink_security_rx_t* rx,
                                  uint64_t value) {
    if (value < rx->floor || value == UINT64_MAX) {
        return XLINK_DENIED;
    }
    if (!rx->seen || value > rx->high) {
        return XLINK_OK;
    }
    uint64_t distance = rx->high - value;
    if (distance >= rx->width) {
        return XLINK_DENIED;
    }
    return rx->seen & (UINT64_C(1) << (unsigned)distance) ? XLINK_DUPLICATE
                                                          : XLINK_OK;
}

static void commit(xlink_security_rx_t* rx, uint64_t value) {
    if (!rx->seen || value > rx->high) {
        uint64_t delta = value - rx->high;
        rx->seen = rx->seen && delta < rx->width
                       ? (rx->seen << (unsigned)delta) | UINT64_C(1)
                       : UINT64_C(1);
        if (rx->width < 64U) {
            rx->seen &= (UINT64_C(1) << rx->width) - 1U;
        }
        rx->high = value;
    } else {
        rx->seen |= UINT64_C(1) << (unsigned)(rx->high - value);
    }
}

static xlink_status_t receive(xlink_security_rx_t* rx, const uint8_t* wire,
                              uint8_t* scratch, size_t plain_size,
                              xlink_security_accept_fn accept, void* context,
                              const xlink_protected_view_t* view) {
    const xlink_security_direction_t* d = rx->direction;
    if (!current_key(d)) {
        return XLINK_DENIED;
    }
    uint8_t n[XLINK_SECURITY_NONCE_SIZE];
    nonce(n, d->nonce_prefix, view->counter);
    scratch[0] = wire[0];
    memcpy(scratch + 1U, view->header, view->header_size);
    bool hop = d->scope == XLINK_PROTECTED_HOP;
    xlink_status_t status = d->aead->open(
        d->key_context, n, view->aad, view->aad_size, hop ? wire : NULL,
        hop ? 1U : 0U, view->text, view->text_size,
        scratch + 1U + view->header_size, view->tag);
    if (status == XLINK_OK) {
        status = xlink_protected_crc(scratch, plain_size);
    }
    if (status == XLINK_OK) {
        xlink_canonical_record_t record;
        status = xlink_canonical_decode(scratch, plain_size, &record);
        if (status == XLINK_OK) {
            if (binding_matches(d, &record) &&
                stamp_allowed(d, view->stamp.epoch != 0U)) {
                xlink_security_evidence_t proof = {
                    .stamp = view->stamp,
                    .counter = view->counter,
                    .subject = d->subject,
                    .association = d->association,
                    .clock_domain = d->clock_domain,
                    .scope = d->scope};
                commit(rx, view->counter);
                status = accept(context, &record, &proof);
            } else {
                status = XLINK_DENIED;
            }
        }
    }
    wipe(scratch, plain_size);
    return status;
}

xlink_status_t xlink_security_open(xlink_security_rx_t* rx, const uint8_t* wire,
                                   size_t size, uint8_t* scratch,
                                   size_t capacity,
                                   xlink_security_accept_fn accept,
                                   void* context) {
    if (!rx || !rx->direction || !wire || !scratch || !accept) {
        return XLINK_INVALID;
    }
    if (rx->calling) {
        return XLINK_BUSY;
    }
    if (!rx->enabled) {
        return XLINK_DENIED;
    }
    if (size > rx->direction->max_record) {
        return XLINK_NO_SPACE;
    }
    xlink_protected_view_t view;
    xlink_status_t status = xlink_protected_inspect(wire, size, &view);
    if (status != XLINK_OK) {
        return status;
    }
    if (view.association != rx->direction->association ||
        view.scope != rx->direction->scope) {
        return XLINK_DENIED;
    }
    status = can_receive(rx, view.counter);
    if (status != XLINK_OK) {
        return status;
    }
    size_t plain_size = size - XLINK_PROTECTED_OVERHEAD;
    if (plain_size > capacity) {
        return XLINK_NO_SPACE;
    }
    if (overlaps(wire, size, scratch, plain_size)) {
        return XLINK_INVALID;
    }
    rx->calling = true;
    status = receive(rx, wire, scratch, plain_size, accept, context, &view);
    rx->calling = false;
    return status;
}

xlink_status_t xlink_security_rx_close(xlink_security_rx_t* rx) {
    if (!rx || !rx->direction) {
        return XLINK_INVALID;
    }
    if (rx->calling) {
        return XLINK_BUSY;
    }
    *rx = (xlink_security_rx_t){0};
    return XLINK_OK;
}
