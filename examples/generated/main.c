/**
 * \file            main.c
 * \brief           Run two generated application roles through the public API
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "xlink_config.h"
#include "xlink_schema.h"
#include <stdio.h>
#include <string.h>
#include <xlink/codec/compact.h>

extern const xlink_config_t console_config;

typedef struct {
    const xlink_generated_flow_t* plan;
    uint64_t expiry;
    uint8_t bytes[96];
    size_t size;
} handoff_t;

static handoff_t s_mailbox[2];
static uint64_t s_now = 100;
static xlink_delivery_token_t s_received;
static unsigned s_adoptions, s_writes, s_completions;
static uint16_t s_limit;
static bool s_success;

uint64_t example_clock(void* context) {
    (void)context;
    return s_now;
}

static bool matches(const xlink_generated_address_t* address, uint16_t domain,
                    uint16_t node, uint16_t endpoint, uint64_t generation) {
    return address->domain == domain && address->node == node &&
           address->endpoint == endpoint && address->generation == generation;
}

xlink_status_t example_send(void* context,
                            const xlink_canonical_record_t* record,
                            uint64_t expiry) {
    (void)context;
    for (size_t i = 0; i < xlink_generated_flow_count; ++i) {
        const xlink_generated_flow_t* f = &xlink_generated_flows[i];
        if (f->kind != record->kind || f->traffic != record->traffic_class ||
            !f->hop_count ||
            !matches(&f->source, record->domain, record->source,
                     record->source_endpoint, record->source_generation) ||
            !matches(&f->target, record->domain, record->destination,
                     record->destination_endpoint, record->target_generation)) {
            continue;
        }
        const xlink_generated_hop_t* hop = &f->hops[0];
        handoff_t* mailbox =
            &s_mailbox[hop->to_role == XLINK_CONFIG_ROLE_console ? 1 : 0];
        if (mailbox->size) {
            return XLINK_BUSY;
        }
        size_t written;
        xlink_status_t status;
        if (hop->mode == XLINK_HOP_COMPACT) {
            status = xlink_compact_encode(
                record->identity.sequence, record->payload,
                record->payload_size, mailbox->bytes, sizeof(mailbox->bytes));
            written = XLINK_COMPACT_RECORD_SIZE;
        } else {
            status = xlink_canonical_encode(record, mailbox->bytes,
                                            sizeof(mailbox->bytes), &written);
        }
        if (status == XLINK_OK) {
            mailbox->size = written;
            mailbox->plan = f;
            mailbox->expiry = expiry;
        }
        return status;
    }
    return XLINK_DENIED;
}

static xlink_status_t ingress(xlink_t* runtime, handoff_t* mailbox) {
    if (!mailbox->size || s_now >= mailbox->expiry) {
        return XLINK_TIMEOUT;
    }
    const xlink_generated_flow_t* f = mailbox->plan;
    xlink_canonical_record_t record;
    if (f->hops[0].mode == XLINK_HOP_COMPACT) {
        xlink_compact_sample_t s;
        xlink_status_t status =
            xlink_compact_decode(mailbox->bytes, mailbox->size, &s);
        if (status != XLINK_OK) {
            return status;
        }
        record = (xlink_canonical_record_t){
            .domain = f->source.domain,
            .source = f->source.node,
            .source_endpoint = f->source.endpoint,
            .source_generation = f->source.generation,
            .destination = f->target.node,
            .destination_endpoint = f->target.endpoint,
            .target_generation = f->target.generation,
            .kind = f->kind,
            .traffic_class = f->traffic,
            .payload = s.payload,
            .payload_size = XLINK_COMPACT_PAYLOAD_SIZE,
            .identity.sequence = s.sequence,
        };
    } else {
        xlink_status_t status =
            xlink_canonical_decode(mailbox->bytes, mailbox->size, &record);
        if (status != XLINK_OK) {
            return status;
        }
    }
    xlink_status_t status = xlink_ingress(
        runtime, &record, s_now, f->lifetime_us ? &mailbox->expiry : NULL);
    if (status != XLINK_BUSY) {
        mailbox->size = 0;
    }
    return status;
}

void example_adopt(void* context, const xlink_kernel_flow_t* flow,
                   const xlink_kernel_message_t* message) {
    (void)context;
    xlink_schema_velocity_t velocity;
    if ((flow->id == XLINK_FLOW_LOCAL_SPEED ||
         flow->id == XLINK_FLOW_DISPLAY_SPEED) &&
        xlink_schema_velocity_decode(message->data, message->size, &velocity) ==
            XLINK_OK &&
        velocity.linear == -123 && velocity.angular == 45) {
        ++s_adoptions;
    }
}

xlink_status_t example_request(void* context, xlink_delivery_token_t request,
                               const uint8_t* bytes, uint16_t size) {
    (void)context;
    xlink_schema_setting_t setting;
    xlink_status_t status = xlink_schema_setting_decode(bytes, size, &setting);
    if (status == XLINK_OK) {
        s_limit = setting.limit;
        s_received = request;
        ++s_writes;
    }
    return status;
}

void example_complete(void* context, xlink_delivery_token_t request,
                      xlink_status_t status, uint8_t outcome,
                      const uint8_t* bytes, uint16_t size) {
    (void)context;
    (void)request;
    xlink_schema_setting_t reply;
    ++s_completions;
    s_success = status == XLINK_OK && outcome == 0U &&
                xlink_schema_setting_decode(bytes, size, &reply) == XLINK_OK &&
                reply.limit == 1200;
}

static bool one(xlink_t* runtime) {
    size_t worked;
    return xlink_step(runtime, 1, &worked) == XLINK_OK && worked == 1;
}

int main(void) {
    xlink_t controller = {0}, console = {0};
    xlink_schema_velocity_t velocity = {.linear = -123, .angular = 45};
    uint8_t velocity_bytes[XLINK_SCHEMA_VELOCITY_BYTES];
    if (xlink_init(&controller, &xlink_generated_config) != XLINK_OK ||
        xlink_init(&console, &console_config) != XLINK_OK ||
        xlink_schema_velocity_encode(velocity_bytes, sizeof(velocity_bytes),
                                     &velocity) != XLINK_OK ||
        xlink_publish(&controller, XLINK_FLOW_LOCAL_SPEED, velocity_bytes,
                      sizeof(velocity_bytes)) != XLINK_OK ||
        s_adoptions != 0 || !one(&controller) || s_adoptions != 1 ||
        xlink_publish_until(&controller, XLINK_FLOW_DISPLAY_SPEED,
                            velocity_bytes, sizeof(velocity_bytes),
                            s_now + 5000U) != XLINK_OK ||
        s_mailbox[1].size != 8U ||
        ingress(&console, &s_mailbox[1]) != XLINK_OK || !one(&console) ||
        s_adoptions != 2) {
        return 1;
    }
    xlink_schema_setting_t setting = {.limit = 1200};
    uint8_t request[XLINK_SCHEMA_SETTING_BYTES];
    xlink_delivery_token_t token;
    if (xlink_schema_setting_encode(request, sizeof(request), &setting) !=
            XLINK_OK ||
        xlink_rpc_call(&controller, XLINK_FLOW_SET_LIMIT, request,
                       sizeof(request), s_now + 80000U, &token) != XLINK_OK ||
        !one(&controller) || ingress(&console, &s_mailbox[1]) != XLINK_OK ||
        !one(&console) || s_writes != 1 || s_limit != 1200 ||
        xlink_rpc_reply(&console, 513U, s_received, 0U, request,
                        sizeof(request)) != XLINK_OK ||
        !one(&console) || s_mailbox[0].size != 74U) {
        return 2;
    }
    /* Drop the first reply. The generated history and lease survive retry. */
    s_mailbox[0].size = 0;
    s_now += 25000U;
    if (!one(&controller) ||
        ingress(&console, &s_mailbox[1]) != XLINK_DUPLICATE || !one(&console) ||
        ingress(&controller, &s_mailbox[0]) != XLINK_OK || s_completions != 1 ||
        !s_success || s_writes != 1 || xlink_deinit(&controller) != XLINK_OK ||
        xlink_deinit(&console) != XLINK_OK) {
        return 3;
    }
    puts("generated runtime: local+remote samples=2; RPC writes=1; "
         "completions=1");
    return 0;
}
