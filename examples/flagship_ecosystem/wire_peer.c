/**
 * \file            wire_peer.c
 * \brief           Binary standard-I/O peer for independent codec
 * interoperability \author          X-Gen Lab \version         1.0.0 \date
 * 2026-12-02 \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/config.h>
#include <xlink/wire.h>

#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
#include <xlink/security.h>
#endif

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

/** \brief           The tool models a bounded network endpoint. */
#define PEER_MTU 2048U

static void reply_to_request(xlink_msg_t* packet, uint8_t* reference) {
    xlink_wire_reference(reference, packet->session, packet->sequence);
    uint16_t source = packet->source;
    packet->source = packet->destination;
    packet->destination = source;
    packet->type = XLINK_RESPONSE;
    packet->session = 42U;
    packet->sequence = 0U;
    packet->flags = 0U;
    packet->extensions = reference;
    packet->extensions_len = XLINK_REFERENCE_SIZE;
}

#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
/** \brief           Exchange deterministic vectors with a public test key only.
 */
static int secure_vector(bool sealing, const xlink_msg_t* sample) {
    uint8_t data[PEER_MTU];
    uint8_t tx[PEER_MTU];
    uint8_t rx[PEER_MTU];
    xlink_security_state_t state;
    xlink_openssl_key_t key = {.id = 7U};
    for (size_t i = 0; i < sizeof(key.bytes); ++i) {
        key.bytes[i] = (uint8_t)i;
    }
    const xlink_openssl_keyring_t keys = {.keys = &key, .count = 1U};
    const xlink_security_peer_t peer = {.node = 9U,
                                        .session = 22U,
                                        .tx_key = 7U,
                                        .rx_key = 7U,
                                        .tx_prefix = 55U,
                                        .rx_prefix = 77U};
    const xlink_security_config_t config = {
        .node = sample->source,
        .session = sample->session,
        .peers = &peer,
        .peer_count = 1U,
        .state = &state,
        .tx_storage = tx,
        .tx_size = sizeof(tx),
        .rx_storage = rx,
        .rx_size = sizeof(rx),
        .ops = &xlink_openssl_chacha20_poly1305,
        .provider = &keys};
    xlink_security_t security = {0};
    xlink_msg_t packet;
    xlink_msg_t result;
    if (xlink_security_init(&security, &config) != XLINK_OK) {
        return 1;
    }
    size_t size = 0U;
    xlink_status_t status;
    if (sealing) {
        status = xlink_security_seal(&security, sample, &result);
    } else {
        size = fread(data, 1U, sizeof(data), stdin);
        status = xlink_wire_decode(data, size, &packet);
        if (status == XLINK_OK && !ferror(stdin) && size < sizeof(data)) {
            status = xlink_security_open(&security, &packet, &result);
            if (status == XLINK_OK) {
                result.flags &= (uint8_t)~XLINK_F_SECURE;
            }
        } else {
            status = XLINK_INVALID;
        }
    }
    if (status == XLINK_OK) {
        status = xlink_wire_encode(&result, data, sizeof(data), &size);
    }
    xlink_security_deinit(&security);
    return status == XLINK_OK && fwrite(data, 1U, size, stdout) == size ? 0 : 1;
}
#endif

int main(int argc, char** argv) {
    if (argc != 2) {
        return 2;
    }
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1 ||
        _setmode(_fileno(stdout), _O_BINARY) == -1) {
        return 1;
    }
#endif
    const uint8_t sample[] = {0U, 128U, 255U};
    uint8_t input[PEER_MTU];
    uint8_t output[PEER_MTU];
    uint8_t reference[XLINK_REFERENCE_SIZE];
    xlink_msg_t packet = {.type = XLINK_DATA,
                          .priority = 3U,
                          .hops = 7U,
                          .source = 2U,
                          .destination = 9U,
                          .port = 0x1234U,
                          .sequence = 65534U,
                          .session = UINT32_C(0x01020304),
                          .payload = sample,
                          .payload_len = sizeof(sample)};
#if XLINK_HAS_SECURITY && XLINK_HAS_OPENSSL
    if (strcmp(argv[1], "seal-vector") == 0 ||
        strcmp(argv[1], "open-vector") == 0) {
        return secure_vector(strcmp(argv[1], "seal-vector") == 0, &packet);
    }
#endif
    if (strcmp(argv[1], "emit") != 0) {
        bool reply = strcmp(argv[1], "reply") == 0;
        if (!reply && strcmp(argv[1], "roundtrip") != 0) {
            return 2;
        }
        size_t size = fread(input, 1U, sizeof(input), stdin);
        if (ferror(stdin) || (size == sizeof(input) && fgetc(stdin) != EOF) ||
            xlink_wire_decode(input, size, &packet) != XLINK_OK) {
            return 1;
        }
        if (reply) {
            if (packet.type != XLINK_REQUEST ||
                packet.flags != XLINK_F_RELIABLE) {
                return 1;
            }
            reply_to_request(&packet, reference);
        }
    }
    size_t size = 0U;
    if (xlink_wire_encode(&packet, output, sizeof(output), &size) != XLINK_OK) {
        return 1;
    }
    return fwrite(output, 1U, size, stdout) == size ? 0 : 1;
}
