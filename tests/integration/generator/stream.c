/**
 * \file            stream.c
 * \brief           Execute generated bounded Stream roles through the SDK
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_config.h"
#include <string.h>

extern const xlink_config_t console_config;

static uint64_t s_now;
static uint8_t s_buffer[4];
static xlink_canonical_record_t s_handoff;
static uint8_t s_copied[4];
static size_t s_written;
static bool s_pending, s_finished;

uint64_t example_clock(void* context) {
    (void)context;
    return s_now;
}

xlink_status_t example_send(void* context,
                            const xlink_canonical_record_t* record,
                            uint64_t expiry) {
    (void)context;
    if (s_pending) {
        return XLINK_BUSY;
    }
    if (record->payload_size > sizeof(s_copied) || expiry <= s_now) {
        return XLINK_DENIED;
    }
    s_handoff = *record;
    if (record->payload_size) {
        memcpy(s_copied, record->payload, record->payload_size);
    }
    s_handoff.payload = s_copied;
    s_pending = true;
    return XLINK_OK;
}

xlink_status_t example_write(void* context, uint32_t offset,
                             const uint8_t* bytes, uint16_t size) {
    (void)context;
    if (offset != s_written || size > sizeof(s_buffer) - s_written) {
        return XLINK_DENIED;
    }
    memcpy(s_buffer + s_written, bytes, size);
    s_written += size;
    return XLINK_OK;
}

xlink_status_t example_finish(void* context, uint32_t total) {
    (void)context;
    if (s_finished || total != sizeof(s_buffer) || s_written != total) {
        return XLINK_DENIED;
    }
    s_finished = true;
    return XLINK_OK;
}

static bool deliver(xlink_t* controller, xlink_t* console) {
    if (!s_pending) {
        return true;
    }
    xlink_t* owner = s_handoff.destination == 257U ? controller : console;
    xlink_status_t status = xlink_ingress(owner, &s_handoff, s_now, NULL);
    s_pending = false;
    return status == XLINK_OK;
}

static bool exchange(xlink_t* controller, xlink_t* console) {
    for (unsigned i = 0; i < 6U; ++i) {
        size_t worked;
        if (xlink_step(controller, 1, &worked) != XLINK_OK ||
            !deliver(controller, console) ||
            xlink_step(console, 1, &worked) != XLINK_OK ||
            !deliver(controller, console)) {
            return false;
        }
        ++s_now;
    }
    return true;
}

int main(void) {
    xlink_t controller = {0}, console = {0};
    const uint8_t expected[] = {0x00, 0x80, 0xff, 0x7f};
    xlink_stream_progress_t progress;
    if (xlink_init(&controller, &xlink_generated_config) != XLINK_OK ||
        xlink_init(&console, &console_config) != XLINK_OK ||
        xlink_runtime_stream_open(&controller, XLINK_FLOW_UPLOAD) != XLINK_OK ||
        !exchange(&controller, &console) ||
        xlink_runtime_stream_write(&controller, XLINK_FLOW_UPLOAD, expected,
                                   sizeof(expected)) != XLINK_OK ||
        !exchange(&controller, &console) ||
        xlink_runtime_stream_finish(&controller, XLINK_FLOW_UPLOAD) !=
            XLINK_OK ||
        !exchange(&controller, &console) ||
        xlink_runtime_stream_progress(&controller, XLINK_FLOW_UPLOAD,
                                      &progress) != XLINK_OK ||
        progress.phase != XLINK_STREAM_FINISHED ||
        progress.next != sizeof(expected) || !s_finished ||
        memcmp(s_buffer, expected, sizeof(expected)) != 0) {
        return 1;
    }

    s_now += UINT64_C(1000000);
    return xlink_deinit(&controller) == XLINK_OK &&
                   xlink_deinit(&console) == XLINK_OK
               ? 0
               : 2;
}
