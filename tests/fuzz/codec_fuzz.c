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

int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    inspect_canonical(bytes, size);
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
