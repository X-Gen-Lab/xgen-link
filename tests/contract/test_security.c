/**
 * \file            test_security.c
 * \brief           Exercise nonce, replay, binding and plaintext ownership
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/security/session.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { BUF = 128 };

typedef struct {
    uint8_t identity[XLINK_SECURITY_KEY_ID_SIZE];
    uint64_t durable;
    unsigned reservations;
    unsigned seals;
    bool fail_store;
    bool fail_seal;
} fixture_t;

static const uint8_t* key_id(void* context) {
    return ((const fixture_t*)context)->identity;
}

static xlink_status_t reserve(void* context,
                              const uint8_t key[XLINK_SECURITY_KEY_ID_SIZE],
                              uint32_t prefix, uint32_t count,
                              uint64_t* first) {
    fixture_t* f = context;
    ++f->reservations;
    if (f->fail_store || memcmp(f->identity, key, sizeof(f->identity)) ||
        prefix != 0x11223344U || count > UINT64_MAX - f->durable) {
        return XLINK_IO;
    }
    *first = f->durable;
    f->durable += count;
    return XLINK_OK;
}

/* This deterministic test provider is only for checking session plumbing.
 * Platform provider tests use the independent ChaCha20-Poly1305 vectors. */
static uint32_t fold(uint32_t h, const uint8_t* data, size_t size) {
    while (size--) {
        h = (h ^ *data++) * UINT32_C(16777619);
    }
    return h;
}

static void make_tag(const fixture_t* fixture,
                     const uint8_t iv[XLINK_SECURITY_NONCE_SIZE],
                     const uint8_t* aad, size_t aad_size, const uint8_t* extra,
                     size_t extra_size, const uint8_t* ciphertext, size_t size,
                     uint8_t tag[XLINK_SECURITY_TAG_SIZE]) {
    uint32_t h = fold(UINT32_C(2166136261), fixture->identity,
                      sizeof(fixture->identity));
    h = fold(h, iv, XLINK_SECURITY_NONCE_SIZE);
    h = fold(h, aad, aad_size);
    h = fold(h, extra, extra_size);
    for (unsigned j = 0; j < XLINK_SECURITY_TAG_SIZE; ++j) {
        h = fold(h + j, ciphertext, size);
        tag[j] = (uint8_t)(h >> (8U * (j % 4U)));
    }
}

static xlink_status_t
fixture_encrypt(void* context, const uint8_t iv[XLINK_SECURITY_NONCE_SIZE],
                const uint8_t* aad, size_t aad_size, const uint8_t* extra,
                size_t extra_size, const uint8_t* data, size_t size,
                uint8_t* out, uint8_t tag[XLINK_SECURITY_TAG_SIZE]) {
    fixture_t* f = context;
    ++f->seals;
    for (size_t i = 0; i < size; ++i) {
        out[i] = data[i] ^ (uint8_t)(iv[i % XLINK_SECURITY_NONCE_SIZE] ^ 0xA5U);
    }
    make_tag(f, iv, aad, aad_size, extra, extra_size, out, size, tag);
    return f->fail_seal ? XLINK_IO : XLINK_OK;
}

static xlink_status_t
fixture_decrypt(void* context, const uint8_t iv[XLINK_SECURITY_NONCE_SIZE],
                const uint8_t* aad, size_t aad_size, const uint8_t* extra,
                size_t extra_size, const uint8_t* data, size_t size,
                uint8_t* out, const uint8_t tag[XLINK_SECURITY_TAG_SIZE]) {
    uint8_t expected[XLINK_SECURITY_TAG_SIZE];
    make_tag(context, iv, aad, aad_size, extra, extra_size, data, size,
             expected);
    for (size_t i = 0; i < size; ++i) {
        out[i] = data[i] ^ (uint8_t)(iv[i % XLINK_SECURITY_NONCE_SIZE] ^ 0xA5U);
    }
    return memcmp(expected, tag, sizeof(expected)) ? XLINK_DENIED : XLINK_OK;
}

static const xlink_security_aead_t provider = {
    .key_namespace = key_id, .seal = fixture_encrypt, .open = fixture_decrypt};

typedef struct {
    size_t size;
    uint8_t bytes[BUF];
} packet_t;

typedef struct {
    xlink_security_rx_t* rx;
    unsigned calls;
    uint64_t last;
    uint8_t hop;
    uint8_t scope;
    xlink_status_t next_status;
} observed_t;

static xlink_status_t accept(void* context,
                             const xlink_canonical_record_t* record,
                             const xlink_security_evidence_t* evidence) {
    observed_t* seen = context;
    if (record->payload_size != 1U || record->payload[0] != 42U ||
        evidence->subject != 24U || evidence->clock_domain != 5U ||
        evidence->stamp.epoch != 3U || evidence->stamp.reading_us != 20000 ||
        evidence->scope != seen->scope ||
        xlink_security_rx_close(seen->rx) != XLINK_BUSY) {
        return XLINK_IO;
    }
    ++seen->calls;
    seen->last = evidence->counter;
    seen->hop = record->remaining_hops;
    return seen->next_status;
}

static bool zeroed(const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        if (data[i]) {
            return false;
        }
    }
    return true;
}

static xlink_status_t packet(packet_t* p, uint64_t target) {
    const uint8_t value = 42;
    const xlink_canonical_record_t sample = {.payload = &value,
                                             .payload_size = 1,
                                             .domain = 1,
                                             .source = 2,
                                             .destination = 3,
                                             .source_endpoint = 10,
                                             .destination_endpoint = 11,
                                             .source_generation = 4,
                                             .target_generation = target,
                                             .traffic_class = 2,
                                             .kind = XLINK_CANONICAL_SAMPLE,
                                             .remaining_hops = 2};
    return xlink_canonical_encode(&sample, p->bytes, sizeof(p->bytes),
                                  &p->size);
}

static xlink_status_t submit(xlink_security_tx_t* tx, const packet_t* p,
                             packet_t* out) {
    static const xlink_protected_stamp_t stamp = {.epoch = 3,
                                                  .reading_us = 20000};
    return xlink_security_seal(tx, p->bytes, p->size, &stamp, out->bytes,
                               sizeof(out->bytes), &out->size);
}

static xlink_status_t deliver(xlink_security_rx_t* rx, const packet_t* p,
                              uint8_t scratch[BUF], observed_t* seen) {
    return xlink_security_open(rx, p->bytes, p->size, scratch, BUF, accept,
                               seen);
}

static int lifecycle(fixture_t* f, const xlink_security_direction_t* direction,
                     const xlink_security_counter_config_t* config) {
    xlink_security_counter_t lease = {0};
    xlink_security_tx_t tx = {0}, alias = {0};
    xlink_security_rx_t rx = {0};
    observed_t seen = {.rx = &rx, .scope = XLINK_PROTECTED_END};
    packet_t plain, first, saved9, saved10, output, high;
    uint8_t scratch[BUF];

    CHECK(packet(&plain, 8) == XLINK_OK);
    CHECK(xlink_security_counter_init(&lease, config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&tx, direction, &lease) == XLINK_OK);
    CHECK(xlink_security_rx_init(&rx, direction, 8) == XLINK_OK);
    CHECK(xlink_security_seal(&tx, plain.bytes, plain.size, NULL, first.bytes,
                              sizeof(first.bytes),
                              &first.size) == XLINK_DENIED);
    CHECK(f->reservations == 0 && f->seals == 0);
    CHECK(submit(&tx, &plain, &first) == XLINK_OK && f->durable == 8);
    CHECK(deliver(&rx, &first, scratch, &seen) == XLINK_DENIED);
    CHECK(xlink_security_rx_enable(&rx, 0) == XLINK_OK);
    CHECK(xlink_security_rx_enable(&rx, 0) == XLINK_BUSY);
    memset(scratch, 0x55, sizeof(scratch));
    --first.bytes[0];
    CHECK(xlink_protected_crc(first.bytes, first.size) == XLINK_OK);
    CHECK(deliver(&rx, &first, scratch, &seen) == XLINK_OK);
    CHECK(seen.calls == 1 && seen.last == 0 && seen.hop == 1);
    CHECK(zeroed(scratch, first.size - XLINK_PROTECTED_OVERHEAD));
    CHECK(scratch[first.size - XLINK_PROTECTED_OVERHEAD] == 0x55);
    CHECK(deliver(&rx, &first, scratch, &seen) == XLINK_DUPLICATE);
    CHECK(seen.calls == 1);
    CHECK(deliver(&rx, &plain, scratch, &seen) != XLINK_OK && seen.calls == 1);

    xlink_security_direction_t alternate = *direction;
    alternate.association = 12;
    CHECK(xlink_security_tx_init(&alias, &alternate, &lease) == XLINK_OK);
    CHECK(submit(&alias, &plain, &output) == XLINK_OK);
    xlink_protected_view_t frame;
    CHECK(xlink_protected_inspect(output.bytes, output.size, &frame) ==
          XLINK_OK);
    CHECK(frame.counter == 1 && frame.association == 12 &&
          f->reservations == 1);
    CHECK(deliver(&rx, &output, scratch, &seen) == XLINK_DENIED);

    f->fail_seal = true;
    memset(output.bytes, 0x55, sizeof(output.bytes));
    output.size = 99;
    CHECK(submit(&tx, &plain, &output) == XLINK_IO && output.size == 99);
    CHECK(zeroed(output.bytes, first.size) && output.bytes[first.size] == 0x55);
    f->fail_seal = false;
    for (unsigned i = 3; i <= 10; ++i) {
        CHECK(submit(&tx, &plain, &output) == XLINK_OK);
        CHECK(xlink_protected_inspect(output.bytes, output.size, &frame) ==
              XLINK_OK);
        CHECK(frame.counter == i);
        if (i == 9) {
            saved9 = output;
        } else if (i == 10) {
            saved10 = output;
        }
    }
    CHECK(f->durable == 16 && f->reservations == 2);
    CHECK(deliver(&rx, &saved10, scratch, &seen) == XLINK_OK &&
          seen.last == 10);

    high = saved10;
    high.bytes[6] = 50; /* Tamper clear counter through a repaired link CRC. */
    CHECK(xlink_protected_crc(high.bytes, high.size) == XLINK_OK);
    CHECK(deliver(&rx, &high, scratch, &seen) == XLINK_DENIED &&
          seen.last == 10);
    CHECK(zeroed(scratch, high.size - XLINK_PROTECTED_OVERHEAD));

    CHECK(xlink_security_tx_close(&alias) == XLINK_OK);
    alternate.association = direction->association;
    alternate.target_generation = 9;
    /* A valid high counter with the wrong target generation must not consume
     * the receive window. A second issuer obtains a disjoint durable range. */
    f->durable = 50;
    xlink_security_counter_t rejected_issuer = {0};
    CHECK(xlink_security_counter_init(&rejected_issuer, config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&alias, &alternate, &rejected_issuer) ==
          XLINK_OK);
    CHECK(packet(&high, 9) == XLINK_OK);
    CHECK(submit(&alias, &high, &output) == XLINK_OK);
    CHECK(deliver(&rx, &output, scratch, &seen) == XLINK_DENIED &&
          seen.last == 10);
    CHECK(zeroed(scratch, output.size - XLINK_PROTECTED_OVERHEAD));
    seen.next_status = XLINK_BUSY;
    CHECK(deliver(&rx, &saved9, scratch, &seen) == XLINK_BUSY &&
          seen.last == 9);
    CHECK(deliver(&rx, &saved9, scratch, &seen) == XLINK_DUPLICATE);
    CHECK(seen.calls == 3);
    CHECK(deliver(&rx, &first, scratch, &seen) == XLINK_DENIED);

    CHECK(xlink_security_rx_close(&rx) == XLINK_OK);
    CHECK(xlink_security_rx_init(&rx, direction, 64) == XLINK_OK);
    CHECK(deliver(&rx, &saved10, scratch, &seen) == XLINK_DENIED);
    const uint64_t floor = f->durable;
    CHECK(xlink_security_rx_enable(&rx, floor) == XLINK_OK);
    CHECK(deliver(&rx, &saved10, scratch, &seen) == XLINK_DENIED);
    xlink_security_counter_t rebooted = {0};
    xlink_security_tx_t restarted = {0};
    CHECK(xlink_security_counter_init(&rebooted, config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&restarted, direction, &rebooted) == XLINK_OK);
    CHECK(submit(&restarted, &plain, &output) == XLINK_OK);
    seen.next_status = XLINK_OK;
    CHECK(deliver(&rx, &output, scratch, &seen) == XLINK_OK &&
          seen.last == floor);
    CHECK(f->durable == floor + 8U);
    CHECK(xlink_security_rx_close(&rx) == XLINK_OK);
    CHECK(xlink_security_tx_close(&tx) == XLINK_OK);
    CHECK(xlink_security_tx_close(&alias) == XLINK_OK);
    CHECK(xlink_security_tx_close(&restarted) == XLINK_OK);
    return 0;
}

static int hop_and_storage(fixture_t* f,
                           const xlink_security_direction_t* direction,
                           const xlink_security_counter_config_t* config) {
    xlink_security_direction_t hop = *direction;
    hop.scope = XLINK_PROTECTED_HOP;
    xlink_security_counter_t lease = {0};
    xlink_security_tx_t tx = {0};
    xlink_security_rx_t rx = {0};
    observed_t seen = {.rx = &rx, .scope = XLINK_PROTECTED_HOP};
    packet_t plain, output;
    uint8_t scratch[BUF];

    CHECK(packet(&plain, 8) == XLINK_OK);
    CHECK(xlink_security_counter_init(&lease, config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&tx, &hop, &lease) == XLINK_OK);
    CHECK(xlink_security_rx_init(&rx, &hop, 8) == XLINK_OK);
    CHECK(xlink_security_rx_enable(&rx, f->durable) == XLINK_OK);
    CHECK(submit(&tx, &plain, &output) == XLINK_OK);
    --output.bytes[0];
    CHECK(xlink_protected_crc(output.bytes, output.size) == XLINK_OK);
    CHECK(deliver(&rx, &output, scratch, &seen) == XLINK_DENIED && !seen.calls);
    ++output.bytes[0];
    CHECK(xlink_protected_crc(output.bytes, output.size) == XLINK_OK);
    CHECK(deliver(&rx, &output, scratch, &seen) == XLINK_OK && seen.calls == 1);

    xlink_security_counter_t unconfirmed = {0};
    xlink_security_tx_t blocked = {0};
    CHECK(xlink_security_counter_init(&unconfirmed, config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&blocked, direction, &unconfirmed) ==
          XLINK_OK);
    f->fail_store = true;
    unsigned seals = f->seals, reservations = f->reservations;
    CHECK(submit(&blocked, &plain, &output) == XLINK_IO);
    f->fail_store = false;
    CHECK(submit(&blocked, &plain, &output) == XLINK_DENIED);
    CHECK(f->seals == seals && f->reservations == reservations + 1U);

    xlink_security_counter_t almost_exhausted = {0};
    xlink_security_tx_t end = {0};
    f->durable = UINT64_MAX - 8U;
    CHECK(xlink_security_counter_init(&almost_exhausted, config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&end, direction, &almost_exhausted) ==
          XLINK_OK);
    for (unsigned i = 0; i < 8U; ++i) {
        CHECK(submit(&end, &plain, &output) == XLINK_OK);
    }
    xlink_protected_view_t view;
    CHECK(xlink_protected_inspect(output.bytes, output.size, &view) ==
          XLINK_OK);
    CHECK(view.counter == UINT64_MAX - 1U && f->durable == UINT64_MAX);
    CHECK(submit(&end, &plain, &output) == XLINK_IO);
    CHECK(submit(&end, &plain, &output) == XLINK_DENIED);
    return 0;
}

int main(void) {
    fixture_t f = {.identity = {3}};
    const xlink_security_counter_config_t config = {.reserve = reserve,
                                                    .context = &f,
                                                    .key_namespace = {3},
                                                    .nonce_prefix = 0x11223344U,
                                                    .lease_size = 8};
    xlink_security_direction_t direction = {.aead = &provider,
                                            .key_context = &f,
                                            .key_namespace = {3},
                                            .source_generation = 4,
                                            .target_generation = 8,
                                            .subject = 24,
                                            .association = 11,
                                            .nonce_prefix = 0x11223344U,
                                            .domain = 1,
                                            .source = 2,
                                            .destination = 3,
                                            .source_endpoint = 10,
                                            .destination_endpoint = 11,
                                            .max_record = BUF,
                                            .clock_domain = 5,
                                            .kind = XLINK_CANONICAL_SAMPLE,
                                            .traffic_class = 2,
                                            .scope = XLINK_PROTECTED_END,
                                            .require_stamp = true};
    xlink_security_rx_t wrong = {0};
    direction.key_namespace[0] = 2;
    CHECK(xlink_security_rx_init(&wrong, &direction, 8) == XLINK_DENIED);
    direction.key_namespace[0] = 3;
    CHECK(lifecycle(&f, &direction, &config) == 0);
    CHECK(hop_and_storage(&f, &direction, &config) == 0);
    return 0;
}
