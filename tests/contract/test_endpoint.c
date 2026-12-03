/**
 * \file            test_endpoint.c
 * \brief           Verify Compact publication, driver handoff and caller reuse
 * \author          X-Gen Lab
 * \version         2.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/bindings/can/publisher.h>

#define CHECK(test)                                                            \
    do {                                                                       \
        if (!(test)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);         \
            abort();                                                           \
        }                                                                      \
    } while (0)

typedef struct {
    uint8_t last[8];
    unsigned calls;
    xlink_status_t response;
} copied_driver_t;

static xlink_status_t copy_compact(void* context,
                                   const xlink_transport_frame_t* wire) {
    copied_driver_t* driver = context;
    CHECK(wire->can_id == UINT32_C(0x08000123) &&
          wire->flags == XLINK_TRANSPORT_EXTENDED);
    CHECK(wire->size == sizeof(driver->last));
    memcpy(driver->last, wire->data, wire->size);
    ++driver->calls;
    return driver->response;
}

static void compact_publisher_contract(void) {
    copied_driver_t driver = {0};
    xlink_transport_compact_publisher_t port = {
        .can_id = UINT32_C(0x08000123),
        .source_generation = 7,
        .target_generation = 9,
        .requirements = XLINK_TRANSPORT_TRUSTED_LINK,
        .copy = copy_compact,
        .context = &driver};
    uint8_t velocity[] = {0x85, 0xff, 0x2d, 0};
    xlink_kernel_message_t sample = {.source_generation = 7,
                                     .target_generation = 9,
                                     .sequence = UINT32_C(0x01020304),
                                     .data = velocity,
                                     .size = sizeof(velocity)};
    port.requirements = 0;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_DENIED);
    const uint8_t extra_features[] = {XLINK_TRANSPORT_REQUIRE_AUTH,
                                      XLINK_TRANSPORT_REQUIRE_SOURCE_CLOCK};
    for (size_t i = 0; i < sizeof(extra_features); ++i) {
        port.requirements = XLINK_TRANSPORT_TRUSTED_LINK | extra_features[i];
        CHECK(xlink_transport_compact_publish(&port, &sample) ==
              XLINK_UNSUPPORTED);
    }
    port.requirements = XLINK_TRANSPORT_TRUSTED_LINK;
    port.can_id |= UINT32_C(1) << 29;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_INVALID);
    port.can_id = UINT32_C(0x08000123);
    --sample.source_generation;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_DENIED);
    ++sample.source_generation;
    --sample.target_generation;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_DENIED);
    ++sample.target_generation;
    const xlink_kernel_rpc_t rpc = {.requester_generation = 7};
    sample.rpc = &rpc;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_UNSUPPORTED);
    sample.rpc = NULL;
    const uint64_t deadline = 50;
    sample.expires_us = &deadline;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_UNSUPPORTED);
    sample.expires_us = NULL;
    sample.size = 3;
    CHECK(xlink_transport_compact_publish(&port, &sample) == XLINK_INVALID);
    sample.size = sizeof(velocity);
    CHECK(driver.calls == 0);

    const xlink_status_t results[] = {XLINK_BUSY, XLINK_IO, XLINK_OK};
    const uint8_t expected[] = {4, 3, 2, 1, 0x85, 0xff, 0x2d, 0};
    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); ++i) {
        driver.response = results[i];
        CHECK(xlink_transport_compact_publish(&port, &sample) == results[i]);
        CHECK(driver.calls == i + 1U &&
              !memcmp(driver.last, expected, sizeof(expected)));
    }
    memset(velocity, 0, sizeof(velocity));
    CHECK(!memcmp(driver.last, expected, sizeof(expected)));
}

int main(void) {
    compact_publisher_contract();
    return 0;
}
