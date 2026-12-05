/**
 * \file            compact.c
 * \brief           Deliver a Compact CAN sample to a local endpoint
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "m3_vectors.h"
#include <string.h>
#include <xlink/bindings/can/endpoint.h>
#include <xlink/codec/compact.h>
#if __STDC_HOSTED__
#include <stdio.h>
#endif

#define FLOW UINT32_C(70001)
#define ID   UINT32_C(0x08000123)

enum { SOURCE = 0x0101, DEST = 0x0102, LINK_GENERATION = 1 };

static xlink_kernel_t s_kernel;
static xlink_transport_endpoint_t s_port;
static uint8_t s_payload[4];
static uint8_t s_adopted;
static xlink_kernel_node_t s_nodes[] = {{.id = DEST}, {.id = SOURCE}};
static xlink_kernel_slot_t s_slot = {.data = s_payload,
                                     .capacity = sizeof(s_payload)};

static void adopt(void* context, const xlink_kernel_flow_t* flow,
                  const xlink_kernel_message_t* sample) {
    (void)context;
    if (flow->id == FLOW && sample->source_generation == 7 &&
        sample->target_generation == 9 &&
        sample->sequence == UINT32_C(0x01020304) &&
        sample->size == sizeof(s_payload) &&
        memcmp(sample->data, m3_compact + 4, sizeof(s_payload)) == 0) {
        ++s_adopted;
    }
}

static const xlink_kernel_flow_t s_flow = {
    .id = FLOW,
    .source = SOURCE,
    .source_endpoint = 0x40,
    .destination = DEST,
    .destination_endpoint = 0x41,
    .schema = XLINK_COMPACT_VELOCITY_I16_SCHEMA,
    .size = sizeof(s_payload),
    .window = 1024,
    .kind = XLINK_KERNEL_SAMPLE,
    .traffic_class = XLINK_KERNEL_REALTIME,
    .receive = adopt};
static const xlink_kernel_config_t s_config = {.domain = 1,
                                               .nodes = s_nodes,
                                               .node_count = 2,
                                               .peer_count = 1,
                                               .flows = &s_flow,
                                               .slots = &s_slot,
                                               .flow_count = 1};
static const xlink_transport_rx_lane_t s_lane = {.can_id = ID,
                                                 .peer = 17,
                                                 .channel = 3,
                                                 .max_record = 8,
                                                 .mode =
                                                     XLINK_TRANSPORT_COMPACT,
                                                 .lifetime_us = 5000,
                                                 .silence_us = 10000000,
                                                 .residence_us = 200000,
                                                 .rate_hz = 100,
                                                 .burst = 1,
                                                 .window = 1024};
static const xlink_transport_map_t s_map = {.lane = &s_lane,
                                            .generation = LINK_GENERATION,
                                            .source_generation = 7,
                                            .target_generation = 9,
                                            .flow_id = FLOW,
                                            .requirements =
                                                XLINK_TRANSPORT_TRUSTED_LINK};
#if !defined(M3_DIRECT)
static xlink_transport_rx_t s_rx;
static uint8_t s_rx_data[sizeof(m3_compact)];
static xlink_transport_rx_slot_t s_rx_slot = {.data = s_rx_data,
                                              .capacity = sizeof(s_rx_data)};
static const xlink_transport_rx_config_t s_rx_config = {
    .lanes = &s_lane,
    .slots = &s_rx_slot,
    .lane_count = 1,
    .max_active = 1,
    .interface_id = 1,
    .accept = xlink_transport_compact_accept,
    .context = &s_port};

#endif

static xlink_status_t feed(const xlink_transport_frame_t* frame, uint32_t now) {
#if defined(M3_DIRECT)
    /* A dedicated synchronous driver owns the one-frame handoff in this
     * deployment. It supplies checked geometry, trusted mapping and time. */
    if (!xlink_transport_frame_valid(frame, XLINK_TRANSPORT_CLASSIC_MTU) ||
        frame->can_id != s_lane.can_id || frame->size != s_lane.max_record) {
        return XLINK_DENIED;
    }
    const xlink_transport_rx_record_t record = {
        .lane = &s_lane,
        .interface_id = 1,
        .generation = LINK_GENERATION,
        .started_us = now,
        .deadline_us = (uint64_t)now + s_lane.lifetime_us,
        .data = frame->data,
        .size = frame->size};
    return xlink_transport_compact_accept(&s_port, &record);
#else
    bool consumed;
    xlink_status_t result =
        xlink_transport_rx_feed(&s_rx, frame, now, &consumed);
    return consumed ? result : XLINK_BUSY;
#endif
}

int main(void) {
    const xlink_transport_barrier_t proof = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    const xlink_transport_frame_t frame = {.can_id = ID,
                                           .size = sizeof(m3_compact),
                                           .data = m3_compact,
                                           .flags = XLINK_TRANSPORT_EXTENDED};
    size_t work;
    if (xlink_kernel_init(&s_kernel, &s_config) != XLINK_OK ||
        xlink_kernel_bind(&s_kernel, SOURCE, 7) != XLINK_OK ||
        xlink_kernel_bind(&s_kernel, DEST, 9) != XLINK_OK ||
        xlink_transport_endpoint_init(&s_port, &s_kernel, 1, &s_map, 1) !=
            XLINK_OK) {
        return 1;
    }
#if defined(M3_DIRECT)
    if (!xlink_transport_barrier_ready(&proof, s_lane.residence_us,
                                       s_lane.residence_us)) {
        return 1;
    }
#else
    if (xlink_transport_rx_init(&s_rx, &s_rx_config) != XLINK_OK ||
        xlink_transport_rx_bind(&s_rx, ID, LINK_GENERATION, &proof,
                                s_lane.residence_us) != XLINK_OK) {
        return 1;
    }
#endif
    if (feed(&frame, s_lane.residence_us + 1) != XLINK_OK || s_adopted != 0 ||
        xlink_kernel_step(&s_kernel, 1, &work) != XLINK_OK || work != 1 ||
        s_adopted != 1 ||
        feed(&frame, s_lane.residence_us + 2) != XLINK_DUPLICATE ||
        xlink_kernel_ready(&s_kernel)) {
        return 2;
    }
#if !defined(M3_DIRECT)
    if (xlink_transport_rx_close(&s_rx, ID, LINK_GENERATION) != XLINK_OK ||
        xlink_transport_rx_deinit(&s_rx) != XLINK_OK) {
        return 3;
    }
#endif
    if (xlink_kernel_quiesce(&s_kernel, SOURCE, 7) != XLINK_OK ||
        xlink_kernel_quiesce(&s_kernel, DEST, 9) != XLINK_OK ||
        xlink_kernel_step(&s_kernel, 2, &work) != XLINK_OK || work != 2 ||
        xlink_kernel_unbind(&s_kernel, SOURCE, 7) != XLINK_OK ||
        xlink_kernel_unbind(&s_kernel, DEST, 9) != XLINK_OK ||
        xlink_kernel_deinit(&s_kernel) != XLINK_OK) {
        return 3;
    }
#if __STDC_HOSTED__
    printf("{\"adoptions\":%u,\"payload_bytes\":%u,\"record_bytes\":%u}\n",
           (unsigned)s_adopted, (unsigned)sizeof(s_payload),
           (unsigned)sizeof(m3_compact));
#endif
    return 0;
}
