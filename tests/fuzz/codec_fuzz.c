/**
 * \file            codec_fuzz.c
 * \brief           Check codec invariants and payload ownership
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdlib.h>
#include <string.h>
#include <xlink/codec/canonical.h>
#include <xlink/codec/compact.h>
#include <xlink/codec/protected.h>

static void inspect_canonical(const uint8_t* bytes, size_t size) {
    xlink_canonical_record_t view = {.source_generation = UINT64_MAX,
                                     .payload = bytes};
    unsigned char before[sizeof(view)];
    memcpy(before, &view, sizeof(view));
    if (xlink_canonical_decode(bytes, size, &view) != XLINK_OK) {
        if (memcmp(before, &view, sizeof(view))) {
            abort();
        }
        return;
    }
    size_t normalized;
    if (view.payload_size > size || size - view.payload_size < 8U ||
        view.payload != bytes + (size - view.payload_size - 8U) ||
        xlink_canonical_size(view.kind, view.payload_size, &normalized) !=
            XLINK_OK ||
        normalized > size) {
        abort();
    }
    /* Re-encoding drops optional unknown extensions. All known bytes must
     * survive a round trip when the record has no other extensions. */
    uint8_t* encoded = malloc(normalized);
    size_t written;
    if (!encoded ||
        xlink_canonical_encode(&view, encoded, normalized, &written) !=
            XLINK_OK ||
        written != normalized ||
        (written == size && memcmp(bytes, encoded, size))) {
        abort();
    }
    xlink_canonical_record_t decoded;
    if (xlink_canonical_decode(encoded, written, &decoded) != XLINK_OK ||
        view.payload_size != decoded.payload_size ||
        memcmp(view.payload, decoded.payload, view.payload_size)) {
        abort();
    }
    free(encoded);
}

static void inspect_transit(const uint8_t* bytes, size_t size) {
    xlink_canonical_hop_t hop = {.serial = UINT64_MAX, .size = 1U};
    unsigned char before[sizeof(hop)];
    memcpy(before, &hop, sizeof(hop));
    if (xlink_canonical_inspect(bytes, size, &hop) != XLINK_OK) {
        if (memcmp(before, &hop, sizeof(hop))) {
            abort();
        }
        return;
    }
    if (size < 5U || hop.size != size || hop.remaining_hops != bytes[0]) {
        abort();
    }
    uint8_t* forwarded = malloc(size);
    if (!forwarded) {
        abort();
    }
    memcpy(forwarded, bytes, size);
    xlink_status_t result = xlink_canonical_forward(forwarded, size, &hop);
    if (hop.remaining_hops == 0U) {
        if (result != XLINK_DENIED || memcmp(bytes, forwarded, size)) {
            abort();
        }
    } else {
        xlink_canonical_hop_t next;
        if (result != XLINK_OK ||
            xlink_canonical_inspect(forwarded, size, &next) != XLINK_OK ||
            next.remaining_hops != hop.remaining_hops - 1U ||
            memcmp(bytes + 1U, forwarded + 1U, size - 5U)) {
            abort();
        }
    }
    free(forwarded);
}

static void inspect_protected(const uint8_t* bytes, size_t size) {
    uint8_t wire[1024];
    if (size < 5U || size > sizeof(wire) ||
        (bytes[1] != XLINK_PROTECTED_HOP && bytes[1] != XLINK_PROTECTED_END)) {
        return;
    }
    memcpy(wire, bytes, size);
    /* Repair the mutated outer CRC to exercise bounded header parsing even
     * when a mutation changes several geometry bytes. */
    if (xlink_protected_crc(wire, size) != XLINK_OK) {
        abort();
    }
    xlink_protected_view_t view = {.counter = UINT64_MAX};
    unsigned char before[sizeof(view)];
    memcpy(before, &view, sizeof(view));
    if (xlink_protected_inspect(wire, size, &view) != XLINK_OK) {
        if (memcmp(before, &view, sizeof(view))) {
            abort();
        }
        return;
    }
    if (view.hop.size != size || view.hop.remaining_hops != bytes[0] ||
        view.scope != bytes[1] || view.aad != wire + 1U ||
        view.aad_size >= size) {
        abort();
    }
    size_t text_offset = 1U + view.aad_size;
    if (view.text != wire + text_offset ||
        view.text_size > size - text_offset) {
        abort();
    }
    size_t tag_offset = text_offset + view.text_size;
    if (view.tag != wire + tag_offset || size - tag_offset != 20U) {
        abort();
    }
    if (view.scope != XLINK_PROTECTED_END) {
        return;
    }
    xlink_status_t status = xlink_canonical_forward(wire, size, &view.hop);
    xlink_protected_view_t next;
    if (memcmp(bytes + 1U, wire + 1U, size - 5U) ||
        xlink_protected_inspect(wire, size, &next) != XLINK_OK ||
        (bytes[0] == 0U
             ? status != XLINK_DENIED || next.hop.remaining_hops != 0U
             : status != XLINK_OK ||
                   next.hop.remaining_hops != bytes[0] - 1U)) {
        abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    inspect_canonical(bytes, size);
    inspect_transit(bytes, size);
    inspect_protected(bytes, size);
    xlink_compact_sample_t sample = {.sequence = UINT32_MAX, .payload = bytes};
    xlink_status_t result = xlink_compact_decode(bytes, size, &sample);
    if (size == XLINK_COMPACT_RECORD_SIZE) {
        uint8_t encoded[XLINK_COMPACT_RECORD_SIZE];
        if (result != XLINK_OK || sample.payload != bytes + 4U ||
            xlink_compact_encode(sample.sequence, sample.payload,
                                 XLINK_COMPACT_PAYLOAD_SIZE, encoded,
                                 sizeof(encoded)) != XLINK_OK ||
            memcmp(bytes, encoded, size)) {
            abort();
        }
    } else if (result == XLINK_OK || sample.sequence != UINT32_MAX ||
               sample.payload != bytes) {
        abort();
    }
    return 0;
}
