/**
 * \file            controller.c
 * \brief           Timed Compact ingress and isolated local controller nodes
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "controller.h"
#include "../topology.h"
#include "feedback_bus.h"
#include <string.h>
#include <xlink/bindings/can/endpoint.h>
#include <xlink/codec/canonical.h>
#include <xlink/time/clock.h>
#include <xlink/transport/budget.h>

#define CONTROL_FLOW    UINT32_C(70001)
#define FEEDBACK_FLOW   UINT32_C(70002)
#define DIAGNOSTIC_FLOW UINT32_C(70003)

enum {
    FEEDBACK_NODE = 0x0104,
    DIAGNOSTIC_NODE = 0x0105,
    FEEDBACK_GENERATION = 2,
    DIAGNOSTIC_GENERATION = 3,
    LINK_GENERATION = 1,
    PERIOD_US = 10000,
    LIFETIME_US = 5000,
    SOURCE_US = 300,
    SUPPLY_US = 200,
    DELIVERY_US = 400,
    TASK_US = 1000
};

typedef struct {
    xlink_kernel_t kernel;
    xlink_transport_rx_t rx;
    uint64_t now_us;
    uint64_t staged_first_us;
    uint32_t first_age_us;
    uint32_t staged_sequence;
    uint32_t reported_sequence;
    uint8_t staged[XLINK_COMPACT_PAYLOAD_SIZE];
    uint8_t reported[XLINK_COMPACT_PAYLOAD_SIZE];
    unsigned adoptions;
    unsigned reports;
    unsigned diagnostics;
    bool pending;
    bool path_open;
} controller_t;

static const xlink_transport_rx_lane_t compact_lane = {
    .can_id = ROBOT_COMPACT_CAN_ID,
    .peer = ROBOT_LEAF_NODE,
    .channel = 3,
    .max_record = XLINK_COMPACT_RECORD_SIZE,
    .mode = XLINK_TRANSPORT_COMPACT,
    .lifetime_us = LIFETIME_US,
    .silence_us = 10000000,
    .residence_us = 200000,
    .rate_hz = 100,
    .burst = 1,
    .window = 1024,
};

static uint64_t clock_us(void* context) {
    return ((const controller_t*)context)->now_us;
}

static void stage(void* context, const xlink_kernel_flow_t* flow,
                  const xlink_kernel_message_t* message) {
    controller_t* c = context;
    (void)flow;
    /* The endpoint derived expiry at first ingress. Using it here preserves
     * the original anchor even when the kernel copy waits to be dispatched. */
    c->staged_first_us = *message->expires_us - (LIFETIME_US - c->first_age_us);
    c->staged_sequence = message->sequence;
    memcpy(c->staged, message->data, sizeof(c->staged));
    c->pending = true;
}

static void record_feedback(void* context, const xlink_kernel_flow_t* flow,
                            const xlink_kernel_message_t* message) {
    controller_t* c = context;
    (void)flow;
    memcpy(c->reported, message->data, sizeof(c->reported));
    c->reported_sequence = message->sequence;
    ++c->reports;
}

static void record_diagnostic(void* context, const xlink_kernel_flow_t* flow,
                              const xlink_kernel_message_t* message) {
    (void)flow;
    (void)message;
    ++((controller_t*)context)->diagnostics;
}

static xlink_status_t adopt(controller_t* c) {
    if (!c->pending) {
        return XLINK_NOT_FOUND;
    }
    xlink_time_interval_t age = {0};
    xlink_status_t result =
        xlink_time_t2(c->path_open, c->first_age_us, c->staged_first_us,
                      c->now_us, 0, &age.upper_us);
    if (result == XLINK_OK) {
        result = xlink_time_check_age(&age, LIFETIME_US, 0);
    }
    if (result != XLINK_OK) {
        c->pending = false;
        return result;
    }
    /* This application reports the linear setpoint after its configured
     * ±100 mm/s clamp. Angular velocity retains its original mrad/s units. */
    int32_t linear = c->staged[0] + (int32_t)c->staged[1] * 256;
    if (linear >= 32768) {
        linear -= 65536;
    }
    if (linear < -100) {
        linear = -100;
    } else if (linear > 100) {
        linear = 100;
    }
    uint16_t encoded = (uint16_t)linear;
    uint8_t applied[] = {(uint8_t)encoded, (uint8_t)(encoded >> 8),
                         c->staged[2], c->staged[3]};
    const xlink_kernel_message_t feedback = {
        .source_generation = ROBOT_CONTROLLER_GENERATION,
        .target_generation = FEEDBACK_GENERATION,
        .sequence = c->staged_sequence,
        .data = applied,
        .size = sizeof(applied),
    };
    result = xlink_kernel_submit(&c->kernel, FEEDBACK_FLOW, &feedback);
    if (result == XLINK_OK) {
        ++c->adoptions;
        c->pending = false;
    }
    return result;
}

static xlink_status_t admit_path(const xlink_transport_bounds_t* bounds,
                                 xlink_transport_response_t* response) {
    static const xlink_transport_demand_t control = {.frame_us = ROBOT_FRAME_US,
                                                     .frame_count = 1,
                                                     .deadline_us = LIFETIME_US,
                                                     .period_us = PERIOD_US};
    static const xlink_transport_interference_t higher = {
        .cost_us = ROBOT_FRAME_US,
        .period_us = ROBOT_FEEDBACK_PERIOD_US,
        .burst = 1};
    return xlink_transport_admit(&control, bounds, &higher, 1, response);
}

static xlink_status_t feed(controller_t* c, const uint8_t* bytes) {
    const xlink_transport_frame_t frame = {.can_id = compact_lane.can_id,
                                           .size = XLINK_COMPACT_RECORD_SIZE,
                                           .data = bytes,
                                           .flags = XLINK_TRANSPORT_EXTENDED};
    bool consumed;
    xlink_status_t result =
        xlink_transport_rx_feed(&c->rx, &frame, c->now_us, &consumed);
    return consumed ? result : XLINK_BUSY;
}

static bool step(controller_t* c, size_t budget) {
    size_t worked;
    return xlink_kernel_step(&c->kernel, budget, &worked) == XLINK_OK &&
           worked == budget;
}

static bool run_fresh(controller_t* c, const uint8_t* input) {
    xlink_kernel_rpc_t rpc = {.message_id = 1,
                              .requester_generation = DIAGNOSTIC_GENERATION,
                              .transaction_id = 1};
    const xlink_kernel_message_t log_read = {
        .source_generation = DIAGNOSTIC_GENERATION,
        .target_generation = DIAGNOSTIC_GENERATION,
        .rpc = &rpc};
    if (xlink_kernel_submit(&c->kernel, DIAGNOSTIC_FLOW, &log_read) !=
        XLINK_OK) {
        return false;
    }
    ++rpc.message_id;
    ++rpc.transaction_id;
    if (xlink_kernel_submit(&c->kernel, DIAGNOSTIC_FLOW, &log_read) !=
            XLINK_BUSY ||
        feed(c, input) != XLINK_OK) {
        return false;
    }
    c->now_us += DELIVERY_US;
    if (!step(c, 1) || !c->pending) {
        return false;
    }
    c->now_us += TASK_US;
    if (adopt(c) != XLINK_OK ||
        xlink_kernel_submit(&c->kernel, DIAGNOSTIC_FLOW, &log_read) !=
            XLINK_BUSY ||
        xlink_kernel_quiesce(&c->kernel, DIAGNOSTIC_NODE,
                             DIAGNOSTIC_GENERATION) != XLINK_OK ||
        xlink_kernel_unbind(&c->kernel, DIAGNOSTIC_NODE,
                            DIAGNOSTIC_GENERATION) != XLINK_BUSY) {
        return false;
    }
    /* Two bounded owner items discard the queued diagnostic and drain that
     * node. The next owner item still delivers the reserved sibling feedback.
     */
    return step(c, 2) && !c->diagnostics && !c->reports &&
           xlink_kernel_unbind(&c->kernel, DIAGNOSTIC_NODE,
                               DIAGNOSTIC_GENERATION) == XLINK_OK &&
           step(c, 1) && c->reports == 1;
}

static bool inject_later(controller_t* c, uint32_t sequence,
                         const uint8_t* payload) {
    uint8_t bytes[XLINK_COMPACT_RECORD_SIZE];
    return xlink_compact_encode(sequence, payload, XLINK_COMPACT_PAYLOAD_SIZE,
                                bytes, sizeof(bytes)) == XLINK_OK &&
           feed(c, bytes) == XLINK_OK && step(c, 1) && c->pending;
}

static bool run_faults(controller_t* c, const xlink_compact_sample_t* input) {
    /* Two new source observations exercise different failures after staging.
     * Neither is allowed to replace the feedback of the first observation. */
    c->now_us = compact_lane.residence_us + PERIOD_US;
    if (!inject_later(c, input->sequence + UINT32_C(1), input->payload)) {
        return false;
    }
    c->now_us += LIFETIME_US - c->first_age_us;
    if (adopt(c) != XLINK_TIMEOUT) {
        return false;
    }
    c->now_us = compact_lane.residence_us + 2U * PERIOD_US;
    if (!inject_later(c, input->sequence + UINT32_C(2), input->payload) ||
        xlink_transport_rx_close(&c->rx, compact_lane.can_id,
                                 LINK_GENERATION) != XLINK_OK) {
        return false;
    }
    c->path_open = false;
    return adopt(c) == XLINK_DENIED && c->reports == 1 && c->adoptions == 1 &&
           !c->pending && !xlink_kernel_ready(&c->kernel);
}

xlink_status_t robot_controller_run(const uint8_t* input, size_t input_size,
                                    uint8_t* status, size_t capacity,
                                    size_t* written) {
    xlink_compact_sample_t sample;
    xlink_status_t result = xlink_compact_decode(input, input_size, &sample);
    if (result != XLINK_OK || !status || !written) {
        return result == XLINK_OK ? XLINK_INVALID : result;
    }
    controller_t c = {0};
    xlink_kernel_node_t nodes[] = {{.id = DIAGNOSTIC_NODE},
                                   {.id = ROBOT_CONTROLLER_NODE},
                                   {.id = FEEDBACK_NODE},
                                   {.id = ROBOT_LEAF_NODE}};
    const xlink_kernel_flow_t flows[] = {
        {.id = FEEDBACK_FLOW,
         .source = ROBOT_CONTROLLER_NODE,
         .source_endpoint = ROBOT_CONTROLLER_ENDPOINT,
         .destination = FEEDBACK_NODE,
         .destination_endpoint = 1,
         .schema = XLINK_COMPACT_VELOCITY_I16_SCHEMA,
         .size = XLINK_COMPACT_PAYLOAD_SIZE,
         .window = 1024,
         .kind = XLINK_KERNEL_SAMPLE,
         .traffic_class = XLINK_KERNEL_CRITICAL,
         .receive = record_feedback,
         .context = &c},
        {.id = CONTROL_FLOW,
         .source = ROBOT_LEAF_NODE,
         .source_endpoint = ROBOT_LEAF_ENDPOINT,
         .destination = ROBOT_CONTROLLER_NODE,
         .destination_endpoint = ROBOT_CONTROLLER_ENDPOINT,
         .schema = XLINK_COMPACT_VELOCITY_I16_SCHEMA,
         .size = XLINK_COMPACT_PAYLOAD_SIZE,
         .window = compact_lane.window,
         .kind = XLINK_KERNEL_SAMPLE,
         .traffic_class = XLINK_KERNEL_REALTIME,
         .timed = true,
         .receive = stage,
         .context = &c},
        {.id = DIAGNOSTIC_FLOW,
         .source = DIAGNOSTIC_NODE,
         .source_endpoint = 1,
         .destination = DIAGNOSTIC_NODE,
         .destination_endpoint = 1,
         .schema = 2,
         .kind = XLINK_KERNEL_REQUEST,
         .traffic_class = XLINK_KERNEL_BACKGROUND,
         .receive = record_diagnostic,
         .context = &c},
    };
    uint8_t feedback[XLINK_COMPACT_PAYLOAD_SIZE],
        control[XLINK_COMPACT_PAYLOAD_SIZE];
    uint64_t expires;
    xlink_kernel_rpc_t history;
    xlink_kernel_slot_t slots[] = {
        {.data = feedback, .capacity = sizeof(feedback)},
        {.data = control, .capacity = sizeof(control), .expires_us = &expires},
        {.rpc = &history},
    };
    const xlink_kernel_config_t local = {.domain = ROBOT_DOMAIN,
                                         .nodes = nodes,
                                         .node_count = 4,
                                         .peer_count = 1,
                                         .flows = flows,
                                         .slots = slots,
                                         .flow_count = 3,
                                         .now = clock_us,
                                         .clock_context = &c};
    uint8_t mailbox[XLINK_COMPACT_RECORD_SIZE];
    xlink_transport_rx_slot_t rx_slot = {.data = mailbox,
                                         .capacity = sizeof(mailbox)};
    xlink_transport_endpoint_t port;
    const xlink_transport_rx_config_t binding = {
        .lanes = &compact_lane,
        .slots = &rx_slot,
        .accept = xlink_transport_compact_accept,
        .context = &port,
        .interface_id = 1,
        .lane_count = 1,
        .max_active = 1};
    const uint64_t generations[] = {DIAGNOSTIC_GENERATION,
                                    ROBOT_CONTROLLER_GENERATION,
                                    FEEDBACK_GENERATION, ROBOT_LEAF_GENERATION};
    if (xlink_kernel_init(&c.kernel, &local) != XLINK_OK ||
        xlink_transport_rx_init(&c.rx, &binding) != XLINK_OK) {
        return XLINK_INVALID;
    }
    for (size_t i = 0; i < local.node_count; ++i) {
        if (xlink_kernel_bind(&c.kernel, nodes[i].id, generations[i]) !=
            XLINK_OK) {
            return XLINK_DENIED;
        }
    }
    static const xlink_transport_bounds_t audited = {
        .lower_frame_us = ROBOT_FRAME_US,
        .committed_frames = 1,
        .other_us = SOURCE_US + SUPPLY_US + DELIVERY_US + TASK_US};
    xlink_transport_response_t response;
    if (admit_path(NULL, &response) != XLINK_UNSUPPORTED ||
        feed(&c, input) != XLINK_DENIED ||
        admit_path(&audited, &response) != XLINK_OK) {
        return XLINK_DENIED;
    }
    c.first_age_us = SOURCE_US + SUPPLY_US + response.channel_us;
    const xlink_transport_freshness_t freshness = {
        .lifespan_us = LIFETIME_US, .age_at_first_us = c.first_age_us};
    const xlink_transport_map_t map = {
        .lane = &compact_lane,
        .freshness = &freshness,
        .generation = LINK_GENERATION,
        .source_generation = ROBOT_LEAF_GENERATION,
        .target_generation = ROBOT_CONTROLLER_GENERATION,
        .flow_id = CONTROL_FLOW,
        .requirements = XLINK_TRANSPORT_TRUSTED_LINK};
    const xlink_transport_barrier_t barrier = {
        .both_closed = true, .queues_drained = true, .mapping_confirmed = true};
    c.now_us = compact_lane.residence_us;
    if (xlink_transport_endpoint_init(&port, &c.kernel, binding.interface_id,
                                      &map, 1) != XLINK_OK ||
        xlink_transport_rx_bind(&c.rx, compact_lane.can_id, LINK_GENERATION,
                                &barrier, c.now_us) != XLINK_OK) {
        return XLINK_DENIED;
    }
    c.path_open = true;
    if (!run_fresh(&c, input) ||
        !robot_feedback_cycle(c.reported_sequence, c.reported) ||
        !run_faults(&c, &sample) || feed(&c, input) != XLINK_DENIED ||
        xlink_transport_rx_deinit(&c.rx) != XLINK_OK) {
        return XLINK_DENIED;
    }
    for (size_t i = 1; i < local.node_count; ++i) {
        if (xlink_kernel_quiesce(&c.kernel, nodes[i].id, generations[i]) !=
                XLINK_OK ||
            !step(&c, 1) ||
            xlink_kernel_unbind(&c.kernel, nodes[i].id, generations[i]) !=
                XLINK_OK) {
            return XLINK_BUSY;
        }
    }
    if (xlink_kernel_deinit(&c.kernel) != XLINK_OK) {
        return XLINK_BUSY;
    }
    const xlink_canonical_record_t report = {
        .source_generation = ROBOT_CONTROLLER_GENERATION,
        .target_generation = ROBOT_HOST_GENERATION,
        .identity.sequence = c.reported_sequence,
        .payload = c.reported,
        .payload_size = sizeof(c.reported),
        .domain = ROBOT_DOMAIN,
        .source = ROBOT_CONTROLLER_NODE,
        .destination = ROBOT_HOST_NODE,
        .source_endpoint = ROBOT_CONTROLLER_ENDPOINT,
        .destination_endpoint = ROBOT_HOST_ENDPOINT,
        .kind = XLINK_CANONICAL_SAMPLE,
        .traffic_class = XLINK_KERNEL_REALTIME,
        .remaining_hops = 2};
    return xlink_canonical_encode(&report, status, capacity, written);
}
