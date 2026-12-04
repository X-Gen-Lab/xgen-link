/**
 * \file            monitor.c
 * \brief           Adopt one routed controller status at the Linux node
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "files.h"
#include "topology.h"
#include <inttypes.h>
#include <xlink/codec/canonical.h>
#include <xlink/codec/compact.h>
#include <xlink/runtime/kernel.h>

typedef struct {
    uint32_t sequence;
    int32_t linear_mm_s;
    int32_t angular_mrad_s;
    bool received;
} observation_t;

static int32_t velocity(const uint8_t* bytes) {
    int32_t value = (int32_t)bytes[0] + (int32_t)bytes[1] * 256;
    return value < 32768 ? value : value - 65536;
}

static void observe(void* context, const xlink_kernel_flow_t* flow,
                    const xlink_kernel_message_t* message) {
    (void)flow;
    observation_t* status = context;
    status->sequence = message->sequence;
    status->linear_mm_s = velocity(message->data);
    status->angular_mrad_s = velocity(message->data + 2);
    status->received = true;
}

static bool consume(const xlink_canonical_record_t* record,
                    observation_t* status) {
    xlink_kernel_node_t nodes[] = {{.id = ROBOT_HOST_NODE},
                                   {.id = ROBOT_CONTROLLER_NODE}};
    uint8_t data[XLINK_COMPACT_PAYLOAD_SIZE];
    const xlink_kernel_flow_t flow = {
        .id = 1,
        .source = ROBOT_CONTROLLER_NODE,
        .source_endpoint = ROBOT_CONTROLLER_ENDPOINT,
        .destination = ROBOT_HOST_NODE,
        .destination_endpoint = ROBOT_HOST_ENDPOINT,
        .schema = XLINK_COMPACT_VELOCITY_I16_SCHEMA,
        .size = sizeof(data),
        .window = 1024,
        .kind = XLINK_KERNEL_SAMPLE,
        .traffic_class = XLINK_KERNEL_REALTIME,
        .receive = observe,
        .context = status};
    xlink_kernel_slot_t slot = {.data = data, .capacity = sizeof(data)};
    const xlink_kernel_config_t config = {.domain = ROBOT_DOMAIN,
                                          .nodes = nodes,
                                          .node_count = 2,
                                          .peer_count = 1,
                                          .flows = &flow,
                                          .slots = &slot,
                                          .flow_count = 1};
    if (record->domain != config.domain ||
        record->kind != XLINK_CANONICAL_SAMPLE ||
        record->traffic_class != flow.traffic_class ||
        record->source != flow.source ||
        record->source_endpoint != flow.source_endpoint ||
        record->destination != flow.destination ||
        record->destination_endpoint != flow.destination_endpoint) {
        return false;
    }
    xlink_kernel_t kernel = {0};
    const xlink_kernel_message_t message = {
        .source_generation = record->source_generation,
        .target_generation = record->target_generation,
        .sequence = record->identity.sequence,
        .data = record->payload,
        .size = record->payload_size};
    size_t worked;
    return xlink_kernel_init(&kernel, &config) == XLINK_OK &&
           xlink_kernel_bind(&kernel, flow.source,
                             ROBOT_CONTROLLER_GENERATION) == XLINK_OK &&
           xlink_kernel_bind(&kernel, flow.destination,
                             ROBOT_HOST_GENERATION) == XLINK_OK &&
           xlink_kernel_ingress(&kernel, flow.id, &message, 0) == XLINK_OK &&
           xlink_kernel_step(&kernel, 1, &worked) == XLINK_OK && worked == 1 &&
           status->received &&
           xlink_kernel_quiesce(&kernel, flow.source,
                                ROBOT_CONTROLLER_GENERATION) == XLINK_OK &&
           xlink_kernel_quiesce(&kernel, flow.destination,
                                ROBOT_HOST_GENERATION) == XLINK_OK &&
           xlink_kernel_step(&kernel, 2, &worked) == XLINK_OK && worked == 2 &&
           xlink_kernel_unbind(&kernel, flow.source,
                               ROBOT_CONTROLLER_GENERATION) == XLINK_OK &&
           xlink_kernel_unbind(&kernel, flow.destination,
                               ROBOT_HOST_GENERATION) == XLINK_OK &&
           xlink_kernel_deinit(&kernel) == XLINK_OK;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        fputs("Usage: xlink_ref_monitor STATUS\n", stderr);
        return 2;
    }
    uint8_t wire[ROBOT_RECORD_CAPACITY];
    size_t size;
    xlink_canonical_record_t record;
    observation_t status = {0};
    if (!robot_read_file(argv[1], wire, sizeof(wire), &size) ||
        xlink_canonical_decode(wire, size, &record) != XLINK_OK ||
        !consume(&record, &status)) {
        fputs("Controller status rejected\n", stderr);
        return 1;
    }
    printf("{\"sequence\":%" PRIu32 ",\"linear_mm_s\":%" PRId32
           ",\"angular_mrad_s\":%" PRId32 "}\n",
           status.sequence, status.linear_mm_s, status.angular_mrad_s);
    return 0;
}
