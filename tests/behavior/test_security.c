/**
 * \file            test_security.c
 * \brief           RFC 8439 vector and authenticated endpoint state contracts
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink/security.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "security:%d: %s\n", __LINE__, #expr);             \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static const xlink_openssl_key_t keys[] = {{
    .id = 7,
    .bytes = {0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a,
              0x8b, 0x8c, 0x8d, 0x8e, 0x8f, 0x90, 0x91, 0x92, 0x93, 0x94, 0x95,
              0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f},
}};
static const xlink_openssl_keyring_t keyring = {keys, 1U};

static int check_rfc8439(void) {
    static const uint8_t nonce[] = {7,    0,    0,    0,    0x40, 0x41,
                                    0x42, 0x43, 0x44, 0x45, 0x46, 0x47};
    static const uint8_t aad[] = {0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1,
                                  0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7};
    static const uint8_t plain[] = "Ladies and Gentlemen of the class of '99: "
                                   "If I could offer you only one "
                                   "tip for the future, sunscreen would be it.";
    static const uint8_t expected[] = {
        0xd3, 0x1a, 0x8d, 0x34, 0x64, 0x8e, 0x60, 0xdb, 0x7b, 0x86, 0xaf, 0xbc,
        0x53, 0xef, 0x7e, 0xc2, 0xa4, 0xad, 0xed, 0x51, 0x29, 0x6e, 0x08, 0xfe,
        0xa9, 0xe2, 0xb5, 0xa7, 0x36, 0xee, 0x62, 0xd6, 0x3d, 0xbe, 0xa4, 0x5e,
        0x8c, 0xa9, 0x67, 0x12, 0x82, 0xfa, 0xfb, 0x69, 0xda, 0x92, 0x72, 0x8b,
        0x1a, 0x71, 0xde, 0x0a, 0x9e, 0x06, 0x0b, 0x29, 0x05, 0xd6, 0xa5, 0xb6,
        0x7e, 0xcd, 0x3b, 0x36, 0x92, 0xdd, 0xbd, 0x7f, 0x2d, 0x77, 0x8b, 0x8c,
        0x98, 0x03, 0xae, 0xe3, 0x28, 0x09, 0x1b, 0x58, 0xfa, 0xb3, 0x24, 0xe4,
        0xfa, 0xd6, 0x75, 0x94, 0x55, 0x85, 0x80, 0x8b, 0x48, 0x31, 0xd7, 0xbc,
        0x3f, 0xf4, 0xde, 0xf0, 0x8e, 0x4b, 0x7a, 0x9d, 0xe5, 0x76, 0xd2, 0x65,
        0x86, 0xce, 0xc6, 0x4b, 0x61, 0x16,
    };
    static const uint8_t tag_expected[] = {0x1a, 0xe1, 0x0b, 0x59, 0x4f, 0x09,
                                           0xe2, 0x6a, 0x7e, 0x90, 0x2e, 0xcb,
                                           0xd0, 0x60, 0x06, 0x91};
    uint8_t cipher[sizeof(expected)];
    uint8_t result[sizeof(expected)];
    uint8_t tag[16];
    CHECK(sizeof(plain) - 1U == sizeof(expected));
    CHECK(xlink_openssl_chacha20_poly1305.seal(
              &keyring, 7, nonce, aad, sizeof(aad), plain, sizeof(cipher),
              cipher, tag) == XLINK_OK);
    CHECK(memcmp(cipher, expected, sizeof(cipher)) == 0);
    CHECK(memcmp(tag, tag_expected, sizeof(tag)) == 0);
    CHECK(xlink_openssl_chacha20_poly1305.open(
              &keyring, 7, nonce, aad, sizeof(aad), cipher, sizeof(cipher), tag,
              result) == XLINK_OK);
    CHECK(memcmp(result, plain, sizeof(cipher)) == 0);
    return 0;
}

static int check_endpoints(void) {
    xlink_security_t a = {0}, b = {0};
    xlink_security_state_t as[1], bs[1];
    uint8_t at[128], ar[128], bt[128], br[128], packet[160];
    const xlink_security_peer_t peers_a[] = {{.node = 2,
                                              .session = 222,
                                              .tx_key = 7,
                                              .rx_key = 7,
                                              .tx_prefix = 0xaaaaU,
                                              .rx_prefix = 0xbbbbU,
                                              .first_tx = UINT64_MAX - 1U}};
    const xlink_security_peer_t peers_b[] = {{.node = 1,
                                              .session = 111,
                                              .tx_key = 7,
                                              .rx_key = 7,
                                              .tx_prefix = 0xbbbbU,
                                              .rx_prefix = 0xaaaaU}};
    xlink_security_config_t ca = {.node = 1,
                                  .session = 111,
                                  .peers = peers_a,
                                  .peer_count = 1,
                                  .state = as,
                                  .tx_storage = at,
                                  .tx_size = sizeof(at),
                                  .rx_storage = ar,
                                  .rx_size = sizeof(ar),
                                  .ops = &xlink_openssl_chacha20_poly1305,
                                  .provider = &keyring};
    xlink_security_config_t cb = {.node = 2,
                                  .session = 222,
                                  .peers = peers_b,
                                  .peer_count = 1,
                                  .state = bs,
                                  .tx_storage = bt,
                                  .tx_size = sizeof(bt),
                                  .rx_storage = br,
                                  .rx_size = sizeof(br),
                                  .ops = &xlink_openssl_chacha20_poly1305,
                                  .provider = &keyring};
    xlink_security_config_t overlapping = ca;
    overlapping.rx_storage = at + 1;
    overlapping.rx_size = sizeof(at) - 1U;
    CHECK(xlink_security_init(&a, &overlapping) == XLINK_INVALID);
    CHECK(xlink_security_init(&a, &ca) == XLINK_OK);
    CHECK(xlink_security_init(&b, &cb) == XLINK_OK);
    CHECK(xlink_security_init(&a, &ca) == XLINK_BUSY);

    static const uint8_t data[] = {0, 1, 2, 0xff};
    xlink_msg_t request = {.source = 1,
                           .destination = 2,
                           .port = 123,
                           .type = XLINK_REQUEST,
                           .session = 111,
                           .sequence = 23,
                           .hops = 3,
                           .priority = 1,
                           .flags = XLINK_F_RELIABLE | XLINK_F_SECURE,
                           .payload = data,
                           .payload_len = sizeof(data)};
    xlink_msg_t sealed, received, opened;
    size_t count;
    CHECK(xlink_security_seal(&a, &request, &sealed) == XLINK_OK);
    static const uint8_t expected[] = {
        0xf7, 0x57, 0x48, 0x74, 0x87, 0x50, 0x92, 0xbe, 0xd6, 0x68,
        0xc8, 0x75, 0xbe, 0x8b, 0x9c, 0x35, 0x1b, 0x6a, 0xa6, 0x60,
    };
    CHECK(sealed.payload_len == sizeof(expected) &&
          sealed.extensions_len == 14);
    CHECK(memcmp(sealed.payload, expected, sizeof(expected)) == 0);
    CHECK(xlink_wire_encode(&sealed, packet, sizeof(packet), &count) ==
          XLINK_OK);
    packet[2]--;
    CHECK(xlink_wire_decode(packet, count, &received) == XLINK_OK);
    received.port++;
    CHECK(xlink_security_open(&b, &received, &opened) == XLINK_DENIED);
    for (size_t i = 0; i < sizeof(data); ++i) {
        CHECK(br[32U + i] == 0U);
    }
    received.port--;
    CHECK(xlink_security_open(&b, &received, &opened) == XLINK_OK);
    CHECK((opened.flags & XLINK_F_SECURE) != 0 && opened.extensions_len == 0);
    CHECK(opened.hops == 2 && opened.payload_len == sizeof(data));
    CHECK(memcmp(opened.payload, data, sizeof(data)) == 0);
    CHECK(xlink_security_open(&b, &received, &opened) == XLINK_DUPLICATE);

    CHECK(xlink_security_seal(&a, &request, &sealed) == XLINK_OK);
    CHECK(xlink_security_open(&b, &sealed, &opened) == XLINK_OK);
    CHECK(xlink_security_seal(&a, &request, &sealed) == XLINK_EXHAUSTED);

    uint8_t ref[XLINK_REFERENCE_SIZE];
    xlink_wire_reference(ref, 111, 23);
    xlink_msg_t ack = {.source = 2,
                       .destination = 1,
                       .port = 123,
                       .type = XLINK_ACK,
                       .session = 222,
                       .sequence = 1,
                       .hops = 1,
                       .flags = XLINK_F_SECURE,
                       .extensions = ref,
                       .extensions_len = sizeof(ref)};
    CHECK(xlink_security_seal(&b, &ack, &sealed) == XLINK_OK);
    CHECK(sealed.payload_len == XLINK_AEAD_TAG_SIZE);
    CHECK(xlink_security_open(&a, &sealed, &opened) == XLINK_OK);
    CHECK(opened.payload_len == 0 &&
          opened.extensions_len == XLINK_REFERENCE_SIZE);
    uint32_t session;
    uint16_t sequence;
    CHECK(xlink_wire_get_reference(&opened, &session, &sequence) == XLINK_OK);
    CHECK(session == 111 && sequence == 23);
    xlink_security_deinit(&a);
    xlink_security_deinit(&b);
    return 0;
}

/* Store complete packets so later seals may reuse the same TX scratch. */
static int check_window(void) {
    xlink_security_t tx = {0}, rx = {0};
    xlink_security_state_t ts, rs;
    uint8_t tt[64], tr[64], rt[64], rr[64], packets[4][64];
    size_t lengths[4] = {0};
    xlink_security_peer_t tp = {.node = 2,
                                .session = 2,
                                .tx_key = 7,
                                .rx_key = 7,
                                .tx_prefix = 1,
                                .rx_prefix = 2};
    xlink_security_peer_t rp = {.node = 1,
                                .session = 1,
                                .tx_key = 7,
                                .rx_key = 7,
                                .tx_prefix = 2,
                                .rx_prefix = 1,
                                .rx_floor = 1};
    xlink_security_config_t tc = {.node = 1,
                                  .session = 1,
                                  .peers = &tp,
                                  .peer_count = 1,
                                  .state = &ts,
                                  .tx_storage = tt,
                                  .tx_size = sizeof(tt),
                                  .rx_storage = tr,
                                  .rx_size = sizeof(tr),
                                  .ops = &xlink_openssl_chacha20_poly1305,
                                  .provider = &keyring};
    xlink_security_config_t rc = tc;
    rc.node = 2;
    rc.session = 2;
    rc.peers = &rp;
    rc.state = &rs;
    rc.tx_storage = rt;
    rc.rx_storage = rr;
    CHECK(xlink_security_init(&tx, &tc) == XLINK_OK);
    CHECK(xlink_security_init(&rx, &rc) == XLINK_OK);

    xlink_msg_t m = {
        .type = XLINK_DATA, .source = 1, .destination = 2, .session = 1};
    static const size_t sample[] = {0, 1, 2, 65};
    size_t next_sample = 0;
    for (size_t i = 0; i <= 65U; ++i) {
        xlink_msg_t sealed;
        CHECK(xlink_security_seal(&tx, &m, &sealed) == XLINK_OK);
        if (i == sample[next_sample]) {
            CHECK(xlink_wire_encode(&sealed, packets[next_sample],
                                    sizeof(packets[0]),
                                    &lengths[next_sample]) == XLINK_OK);
            ++next_sample;
        }
    }
    xlink_msg_t views[4], opened = {.type = XLINK_STREAM};
    for (size_t i = 0; i < 4; ++i) {
        CHECK(xlink_wire_decode(packets[i], lengths[i], &views[i]) == XLINK_OK);
    }
    CHECK(xlink_security_open(&rx, &views[0], &opened) == XLINK_DUPLICATE);
    CHECK(opened.type == XLINK_STREAM);
    CHECK(xlink_security_open(&rx, &views[3], &opened) == XLINK_OK);
    CHECK(xlink_security_open(&rx, &views[1], &opened) == XLINK_DUPLICATE);
    CHECK(xlink_security_open(&rx, &views[2], &opened) == XLINK_OK);
    CHECK(xlink_security_open(&rx, &views[2], &opened) == XLINK_DUPLICATE);
    xlink_msg_t return_data = {
        .type = XLINK_DATA, .source = 2, .destination = 1, .session = 2};
    xlink_msg_t returning;
    CHECK(xlink_security_seal(&rx, &return_data, &returning) == XLINK_OK);
    CHECK(xlink_security_open(&tx, &returning, &opened) == XLINK_OK);

    /* The product reserved [0, 128) for the first incarnation. The new
       sender keeps the actual key and prefix and skips the unused tail. */
    xlink_security_deinit(&tx);
    tc.session = 3;
    tp.first_tx = 128;
    tp.rx_floor = 1;
    CHECK(xlink_security_init(&tx, &tc) == XLINK_OK);
    CHECK(xlink_security_open(&tx, &returning, &opened) == XLINK_DUPLICATE);
    xlink_msg_t fresh;
    CHECK(xlink_security_seal(&tx, &m, &fresh) == XLINK_DENIED);
    m.session = tc.session;
    CHECK(xlink_security_seal(&tx, &m, &fresh) == XLINK_OK);
    CHECK(xlink_security_open(&rx, &fresh, &opened) == XLINK_DENIED);

    /* No traffic or borrowed plaintext crosses the receiver's trust change. */
    xlink_security_deinit(&rx);
    rp.session = tc.session;
    rp.rx_floor = tp.first_tx;
    rp.first_tx = tp.rx_floor;
    CHECK(xlink_security_init(&rx, &rc) == XLINK_OK);
    CHECK(xlink_security_open(&rx, &views[3], &opened) == XLINK_DENIED);
    CHECK(xlink_security_open(&rx, &fresh, &opened) == XLINK_OK);
    CHECK(opened.session == tc.session && rs.rx_high == tp.first_tx);
    CHECK(xlink_security_open(&rx, &fresh, &opened) == XLINK_DUPLICATE);
    CHECK(xlink_security_seal(&rx, &return_data, &returning) == XLINK_OK);
    CHECK(xlink_security_open(&tx, &returning, &opened) == XLINK_OK);
    CHECK(opened.session == rc.session && ts.rx_high == rp.first_tx);
    xlink_security_deinit(&tx);
    xlink_security_deinit(&rx);
    return 0;
}

static int check_storage_and_provisioning(void) {
    xlink_security_t ctx = {0};
    uint8_t tx[48], rx[32];
    xlink_security_state_t state[2];
    xlink_security_peer_t peers[2] = {{.node = 2,
                                       .session = 2,
                                       .tx_key = 7,
                                       .rx_key = 7,
                                       .tx_prefix = 1,
                                       .rx_prefix = 2},
                                      {.node = 3,
                                       .session = 3,
                                       .tx_key = 7,
                                       .rx_key = 7,
                                       .tx_prefix = 3,
                                       .rx_prefix = 1}};
    xlink_security_config_t cfg = {.node = 1,
                                   .session = 1,
                                   .peers = peers,
                                   .peer_count = 2,
                                   .state = state,
                                   .tx_storage = tx,
                                   .tx_size = sizeof(tx),
                                   .rx_storage = rx,
                                   .rx_size = sizeof(rx),
                                   .ops = &xlink_openssl_chacha20_poly1305,
                                   .provider = &keyring};
    CHECK(xlink_security_init(&ctx, &cfg) == XLINK_INVALID);
    peers[1].rx_prefix = 4;
    peers[1].node = 2;
    CHECK(xlink_security_init(&ctx, &cfg) == XLINK_INVALID);
    peers[1].node = 3;
    peers[1].tx_key = 17;
    CHECK(xlink_security_init(&ctx, &cfg) == XLINK_OK);

    uint8_t data = 1;
    xlink_msg_t m = {.source = 1,
                     .destination = 2,
                     .session = 1,
                     .type = XLINK_DATA,
                     .payload = &data,
                     .payload_len = 1};
    xlink_msg_t out = {.type = XLINK_STREAM};
    CHECK(xlink_security_seal(&ctx, &m, &out) == XLINK_NO_SPACE);
    CHECK(out.type == XLINK_STREAM && state[0].tx_next == 0);
    m.payload_len = 0;
    m.destination = 3;
    CHECK(xlink_security_seal(&ctx, &m, &out) == XLINK_DENIED);
    CHECK(out.type == XLINK_STREAM && state[1].tx_next == 1);
    m.destination = 2;
    CHECK(xlink_security_seal(&ctx, &m, &out) == XLINK_OK);
    CHECK(out.payload_len == XLINK_AEAD_TAG_SIZE && state[0].tx_next == 1);
    xlink_security_deinit(&ctx);
    for (size_t i = 0; i < sizeof(tx); ++i) {
        CHECK(tx[i] == 0);
    }
    for (size_t i = 0; i < sizeof(rx); ++i) {
        CHECK(rx[i] == 0);
    }
    return 0;
}

int main(void) {
    return check_rfc8439() || check_endpoints() || check_window() ||
           check_storage_and_provisioning();
}
