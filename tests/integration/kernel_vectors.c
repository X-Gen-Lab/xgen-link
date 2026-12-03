/**
 * \file            kernel_vectors.c
 * \brief           Emit local endpoint observations for the six M1 workloads
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <xlink/runtime/kernel.h>

typedef struct {
    const xlink_kernel_config_t* config;
    unsigned delivered;
} observer_t;

static void observe(void* context, const xlink_kernel_flow_t* flow,
                    const xlink_kernel_message_t* message) {
    observer_t* observer = context;
    ++observer->delivered;
    /* Print the actual callback view, including recovered manifest metadata. */
    printf("%" PRIu32 " %u %u %u %u %u %u %u %u %" PRIu64 " %" PRIu64 " ",
           flow->id, (unsigned)flow->schema, (unsigned)flow->kind,
           (unsigned)flow->traffic_class, (unsigned)observer->config->domain,
           (unsigned)flow->source, (unsigned)flow->source_endpoint,
           (unsigned)flow->destination, (unsigned)flow->destination_endpoint,
           message->source_generation, message->target_generation);
    if (message->rpc != NULL) {
        printf("%" PRIu64 " %" PRIu64 " %" PRIu64 " %u ",
               message->rpc->message_id, message->rpc->requester_generation,
               message->rpc->transaction_id, (unsigned)message->rpc->outcome);
    } else {
        printf("%" PRIu32 " ", message->sequence);
    }
    if (message->size == 0) {
        putchar('-');
    }
    for (uint16_t i = 0; i < message->size; ++i) {
        printf("%02x", (unsigned)message->data[i]);
    }
    putchar('\n');
}

static xlink_status_t publish(xlink_kernel_t* kernel,
                              const xlink_kernel_flow_t* flow, bool wide) {
    const uint64_t prefix = wide ? UINT64_C(0x1234567800000000) : 0;
    uint8_t bytes[256];
    xlink_kernel_rpc_t rpc = {0};
    xlink_kernel_message_t message = {
        .source_generation = prefix + (flow->source == 0x101 ? 7 : 9),
        .target_generation = prefix + (flow->destination == 0x101 ? 7 : 9),
        .size = flow->size,
        .data = flow->size == 0 ? NULL : bytes,
    };
    if (flow->kind == XLINK_KERNEL_SAMPLE) {
        message.sequence = wide ? UINT32_MAX : UINT32_C(0x01020304);
        for (uint16_t i = 0; i < flow->size; ++i) {
            bytes[i] = (uint8_t)i;
        }
        if (flow->schema == 1) {
            const uint8_t velocity[] = {0x85, 0xff, 0x2d, 0};
            memcpy(bytes, velocity, sizeof(velocity));
        }
    } else {
        const bool request = flow->kind == XLINK_KERNEL_REQUEST;
        rpc.message_id = prefix + (request ? 32 : 136);
        rpc.requester_generation = prefix + 7;
        rpc.transaction_id = prefix + 64;
        message.rpc = &rpc;
        bytes[0] = request ? 1 : 42;
        bytes[1] = 0;
    }
    /* All submissions return before the first step; neither input pointer
     * remains valid when observe() is called. */
    return xlink_kernel_submit(kernel, flow->id, &message);
}

int main(int argc, char** argv) {
    const bool wide = argc == 2 && strcmp(argv[1], "--wide") == 0;
    if (argc != 1 && !wide) {
        return 1;
    }
    const uint64_t prefix = wide ? UINT64_C(0x1234567800000000) : 0;
    xlink_kernel_t kernel = {0};
    xlink_kernel_node_t nodes[] = {{.id = 0x101}, {.id = 0x102}};
    observer_t observer = {0};
    xlink_kernel_flow_t flows[] = {
        {.id = 70001,
         .source = 0x101,
         .source_endpoint = 0x40,
         .destination = 0x102,
         .destination_endpoint = 0x41,
         .schema = 1,
         .size = 4,
         .kind = XLINK_KERNEL_SAMPLE,
         .window = 1024,
         .traffic_class = 1},
        {.id = 70002,
         .source = 0x101,
         .source_endpoint = 0x42,
         .destination = 0x102,
         .destination_endpoint = 0x43,
         .schema = 2,
         .size = 0,
         .kind = XLINK_KERNEL_SAMPLE,
         .window = 1024,
         .traffic_class = 1},
        {.id = 70003,
         .source = 0x101,
         .source_endpoint = 0x44,
         .destination = 0x102,
         .destination_endpoint = 0x45,
         .schema = 3,
         .size = 8,
         .kind = XLINK_KERNEL_SAMPLE,
         .window = 1024,
         .traffic_class = 1},
        {.id = 70004,
         .source = 0x101,
         .source_endpoint = 0x46,
         .destination = 0x102,
         .destination_endpoint = 0x47,
         .schema = 4,
         .size = 256,
         .kind = XLINK_KERNEL_SAMPLE,
         .window = 1024,
         .traffic_class = 1},
        {.id = 70005,
         .source = 0x101,
         .source_endpoint = 0x50,
         .destination = 0x102,
         .destination_endpoint = 0x51,
         .schema = 5,
         .size = 2,
         .kind = XLINK_KERNEL_REQUEST,
         .traffic_class = 2},
        {.id = 70006,
         .source = 0x102,
         .source_endpoint = 0x51,
         .destination = 0x101,
         .destination_endpoint = 0x50,
         .schema = 6,
         .size = 2,
         .kind = XLINK_KERNEL_RESPONSE,
         .traffic_class = 2},
    };

    enum { FLOW_COUNT = sizeof(flows) / sizeof(flows[0]) };

    uint8_t motion[4], eight[8], bulk[256], request[2], response[2];
    xlink_kernel_rpc_t request_id, response_id;
    xlink_kernel_slot_t slots[FLOW_COUNT] = {
        {.data = motion, .capacity = sizeof(motion)},
        {0},
        {.data = eight, .capacity = sizeof(eight)},
        {.data = bulk, .capacity = sizeof(bulk)},
        {.data = request, .capacity = sizeof(request), .rpc = &request_id},
        {.data = response, .capacity = sizeof(response), .rpc = &response_id},
    };
    const xlink_kernel_config_t config = {
        .domain = 1,
        .nodes = nodes,
        .node_count = 2,
        .flows = flows,
        .slots = slots,
        .flow_count = FLOW_COUNT,
    };
    observer.config = &config;
    for (size_t i = 0; i < FLOW_COUNT; ++i) {
        flows[i].receive = observe;
        flows[i].context = &observer;
    }
    if (xlink_kernel_init(&kernel, &config) != XLINK_OK ||
        xlink_kernel_bind(&kernel, 0x101, prefix + 7) != XLINK_OK ||
        xlink_kernel_bind(&kernel, 0x102, prefix + 9) != XLINK_OK) {
        return 2;
    }
    for (size_t i = 0; i < FLOW_COUNT; ++i) {
        if (publish(&kernel, &flows[i], wide) != XLINK_OK) {
            return 3;
        }
    }
    size_t count;
    if (xlink_kernel_step(&kernel, 0, &count) != XLINK_OK || count != 0 ||
        observer.delivered != 0) {
        return 4;
    }
    for (size_t i = 0; i < FLOW_COUNT; ++i) {
        if (!xlink_kernel_ready(&kernel) ||
            xlink_kernel_step(&kernel, 1, &count) != XLINK_OK || count != 1 ||
            observer.delivered != i + 1) {
            return 5;
        }
    }
    if (xlink_kernel_ready(&kernel) ||
        xlink_kernel_quiesce(&kernel, 0x101, prefix + 7) != XLINK_OK ||
        xlink_kernel_quiesce(&kernel, 0x102, prefix + 9) != XLINK_OK ||
        xlink_kernel_step(&kernel, 2, &count) != XLINK_OK ||
        xlink_kernel_unbind(&kernel, 0x101, prefix + 7) != XLINK_OK ||
        xlink_kernel_unbind(&kernel, 0x102, prefix + 9) != XLINK_OK ||
        xlink_kernel_deinit(&kernel) != XLINK_OK) {
        return 6;
    }
    return 0;
}
