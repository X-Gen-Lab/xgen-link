/**
 * \file            test_image.c
 * \brief           Ed25519 image interoperability and signed OTA decisions
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/services.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

/* Generated independently with Python cryptography using RFC 8032 test 1's
 * published example seed. Payload byte i is i modulo 251. */
static const uint8_t s_public_key[32] = {
    0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe,
    0xd3, 0xc9, 0x64, 0x07, 0x3a, 0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6,
    0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a,
};

static const uint8_t s_trailer[112] = {
    0x58, 0x4c, 0x49, 0x31, 0x34, 0x12, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00,
    0x11, 0x02, 0x00, 0x00, 0x4e, 0x94, 0x78, 0x9f, 0x8d, 0x2f, 0x84, 0x84,
    0x63, 0xd4, 0xa4, 0x35, 0xb1, 0x27, 0xc7, 0x85, 0xef, 0xea, 0x86, 0x58,
    0x9c, 0x00, 0x80, 0xbc, 0xca, 0x79, 0x54, 0xa9, 0x28, 0x66, 0x90, 0x37,
    0x4b, 0xbb, 0x85, 0x8f, 0xfb, 0x92, 0x1e, 0x68, 0xfc, 0xba, 0x20, 0x75,
    0xd4, 0x6d, 0xd2, 0xfd, 0x8f, 0x5d, 0x26, 0xe0, 0x34, 0x23, 0x34, 0xd8,
    0x3a, 0xb5, 0xcd, 0x01, 0x9b, 0x79, 0xf1, 0x1d, 0xd6, 0xa3, 0x03, 0xd0,
    0x22, 0x64, 0xbb, 0x81, 0x71, 0xce, 0x2e, 0xe1, 0x88, 0x24, 0xa6, 0xfc,
    0x6d, 0xd8, 0xbb, 0xad, 0xf1, 0xf6, 0xdf, 0x3f, 0xb1, 0xdf, 0xfa, 0xe8,
    0x8c, 0xdc, 0x39, 0x0d,
};

#define PAYLOAD_SIZE 529U
#define IMAGE_SIZE   (PAYLOAD_SIZE + sizeof(s_trailer))

typedef struct {
    uint8_t bytes[IMAGE_SIZE];
    xlink_update_state_t state;
    unsigned selections;
} image_slot_t;

static xlink_status_t read_image(void* context, uint32_t offset,
                                 uint8_t* output, size_t size) {
    image_slot_t* slot = context;
    if (offset > IMAGE_SIZE || size > IMAGE_SIZE - offset) {
        return XLINK_IO;
    }
    memcpy(output, slot->bytes + offset, size);
    return XLINK_OK;
}

static xlink_status_t write_image(void* context, uint32_t offset,
                                  const uint8_t* bytes, size_t size) {
    image_slot_t* slot = context;
    if (offset > IMAGE_SIZE || size > IMAGE_SIZE - offset) {
        return XLINK_IO;
    }
    memcpy(slot->bytes + offset, bytes, size);
    return XLINK_OK;
}

static xlink_status_t load(void* context, xlink_update_state_t* state) {
    *state = ((image_slot_t*)context)->state;
    return XLINK_OK;
}

static xlink_status_t save(void* context, const xlink_update_state_t* state) {
    ((image_slot_t*)context)->state = *state;
    return XLINK_OK;
}

static xlink_status_t prepare(void* context, uint32_t id, uint32_t total) {
    (void)id;
    CHECK(total == IMAGE_SIZE);
    memset(((image_slot_t*)context)->bytes, 0xff, total);
    return XLINK_OK;
}

static xlink_status_t verify(void* context, uint32_t id, uint32_t size) {
    (void)id;
    return xlink_image_verify_ed25519(read_image, context, size, s_public_key,
                                      0x1234U, 7U);
}

static xlink_status_t select_boot(void* context,
                                  const xlink_update_state_t* state) {
    image_slot_t* slot = context;
    ++slot->selections;
    return save(context, state);
}

static bool trusted(void* context, const xlink_msg_t* request) {
    (void)context;
    return request->source == 42;
}

static xlink_status_t request(xlink_services_t* services, uint16_t port,
                              const uint8_t* data, uint16_t size) {
    const xlink_msg_t msg = {.type = XLINK_REQUEST,
                             .port = port,
                             .source = 42,
                             .destination = 2,
                             .session = 1,
                             .payload = data,
                             .payload_len = size};
    size_t length;
    return xlink_services_dispatch(services, &msg, NULL, 0, &length);
}

int main(void) {
    image_slot_t slot = {0};
    const xlink_update_ops_t ops = {.load = load,
                                    .save = save,
                                    .read = read_image,
                                    .write = write_image,
                                    .prepare = prepare,
                                    .verify = verify,
                                    .select = select_boot};
    xlink_update_t update = {
        .context = &slot, .ops = &ops, .capacity = IMAGE_SIZE};
    xlink_services_t services = {.update = &update, .authorize = trusted};
    uint8_t begin[8] = {9, 0, 0, 0, IMAGE_SIZE & 0xffU, IMAGE_SIZE >> 8U};
    CHECK(request(&services, XLINK_PORT_UPDATE_BEGIN, begin, sizeof(begin)) ==
          XLINK_OK);

    for (size_t offset = 0; offset < IMAGE_SIZE;) {
        uint8_t chunk[37] = {9};
        size_t length = IMAGE_SIZE - offset;
        if (length > sizeof(chunk) - 8U) {
            length = sizeof(chunk) - 8U;
        }
        chunk[4] = (uint8_t)offset;
        chunk[5] = (uint8_t)(offset >> 8U);
        for (size_t i = 0; i < length; ++i) {
            size_t index = offset + i;
            chunk[8U + i] = index < PAYLOAD_SIZE
                                ? (uint8_t)(index % 251U)
                                : s_trailer[index - PAYLOAD_SIZE];
        }
        CHECK(request(&services, XLINK_PORT_UPDATE_WRITE, chunk,
                      (uint16_t)(length + 8)) == XLINK_OK);
        offset += length;
    }
    CHECK(slot.state.committed == IMAGE_SIZE);
    slot.bytes[1] ^= 1U;
    CHECK(request(&services, XLINK_PORT_UPDATE_FINISH, begin, 4) ==
          XLINK_CORRUPT);
    CHECK(request(&services, XLINK_PORT_UPDATE_ACTIVATE, begin, 4) ==
          XLINK_DENIED);
    slot.bytes[1] ^= 1U;
    slot.bytes[IMAGE_SIZE - 1U] ^= 1U;
    CHECK(request(&services, XLINK_PORT_UPDATE_FINISH, begin, 4) ==
          XLINK_DENIED);
    slot.bytes[IMAGE_SIZE - 1U] ^= 1U;
    CHECK(xlink_image_verify_ed25519(read_image, &slot, IMAGE_SIZE,
                                     s_public_key, 0x1234U,
                                     8U) == XLINK_DENIED);
    CHECK(xlink_image_verify_ed25519(read_image, &slot, IMAGE_SIZE,
                                     s_public_key, 0x5678U,
                                     7U) == XLINK_DENIED);
    CHECK(request(&services, XLINK_PORT_UPDATE_FINISH, begin, 4) == XLINK_OK);
    CHECK(request(&services, XLINK_PORT_UPDATE_ACTIVATE, begin, 4) == XLINK_OK);
    CHECK(slot.selections == 1 && slot.state.phase == XLINK_UPDATE_SELECTED);
    return EXIT_SUCCESS;
}
