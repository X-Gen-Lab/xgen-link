/**
 * \file            main.c
 * \brief           Qualify a bidirectional Linux relay and a live route change
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../files.h"
#include "links.h"

#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <xlink/network/router.h>
#include <xlink/transport/budget.h>

enum { HOST, PRIMARY, ALTERNATE, LINKS };

enum { REQUEST, RESPONSE, STATUS, FLOWS };

enum { REMOTE_INGRESS = (1U << PRIMARY) | (1U << ALTERNATE) };

static const xlink_router_link_t s_links[LINKS] = {
    {.interface_id = 1,
     .peer = 1,
     .max_record = ROBOT_RECORD_CAPACITY,
     .trusted = true},
    {.interface_id = 2,
     .peer = 2,
     .max_record = ROBOT_RECORD_CAPACITY,
     .trusted = true},
    {.interface_id = 3,
     .peer = 2,
     .max_record = ROBOT_RECORD_CAPACITY,
     .trusted = true}};
static const xlink_router_flow_t s_flows[FLOWS] = {
    [REQUEST] = {.id = 1,
                 .ingress = 1U << HOST,
                 .max_residence_us = REF_IO_LIMIT_US,
                 .source = ROBOT_HOST_NODE,
                 .source_endpoint = ROBOT_HOST_ENDPOINT,
                 .source_generation = ROBOT_HOST_GENERATION,
                 .destination_first = ROBOT_CONFIG_NODE,
                 .destination_last = ROBOT_CONFIG_NODE,
                 .destination_endpoint = ROBOT_CONFIG_ENDPOINT,
                 .max_record = ROBOT_RECORD_CAPACITY,
                 .kind = XLINK_CANONICAL_REQUEST,
                 .traffic_class = 2,
                 .requirements = XLINK_TRANSPORT_TRUSTED_LINK},
    [RESPONSE] = {.id = 2,
                  .ingress = REMOTE_INGRESS,
                  .max_residence_us = REF_IO_LIMIT_US,
                  .source = ROBOT_CONFIG_NODE,
                  .source_endpoint = ROBOT_CONFIG_ENDPOINT,
                  .source_generation = ROBOT_CONFIG_GENERATION,
                  .destination_first = ROBOT_HOST_NODE,
                  .destination_last = ROBOT_HOST_NODE,
                  .destination_endpoint = ROBOT_HOST_ENDPOINT,
                  .max_record = ROBOT_RECORD_CAPACITY,
                  .kind = XLINK_CANONICAL_RESPONSE,
                  .traffic_class = 2,
                  .requirements = XLINK_TRANSPORT_TRUSTED_LINK},
    [STATUS] = {.id = 3,
                .ingress = REMOTE_INGRESS,
                .max_residence_us = REF_IO_LIMIT_US,
                .source = ROBOT_CONTROLLER_NODE,
                .source_endpoint = ROBOT_CONTROLLER_ENDPOINT,
                .source_generation = ROBOT_CONTROLLER_GENERATION,
                .destination_first = ROBOT_HOST_NODE,
                .destination_last = ROBOT_HOST_NODE,
                .destination_endpoint = ROBOT_HOST_ENDPOINT,
                .max_record = ROBOT_RECORD_CAPACITY,
                .kind = XLINK_CANONICAL_SAMPLE,
                .traffic_class = 1,
                .requirements = XLINK_TRANSPORT_TRUSTED_LINK}};
static const xlink_router_route_t s_routes[] = {
    {.id = 1, .flow = REQUEST, .link = PRIMARY, .cost = 1},
    {.id = 2, .flow = REQUEST, .link = ALTERNATE, .cost = 2},
    {.id = 3, .flow = RESPONSE, .link = HOST},
    {.id = 4, .flow = STATUS, .link = HOST}};

typedef struct {
    xlink_router_t router;
    xlink_router_config_t config;
    xlink_router_link_state_t states[LINKS];
    xlink_router_slot_t slot;
    uint8_t storage[ROBOT_RECORD_CAPACITY];
    ref_pair_t host;
    ref_pair_t primary;
    ref_pair_t standby;
    ref_can_t can;
    ref_record_t outgoing;
    const char* vcan;
    FILE* trace;
    uint64_t expires;
    xlink_status_t report;
    unsigned records;
    unsigned blocked;
    uint8_t report_link;
    bool occupied;
    bool switched;
    bool started;
} relay_t;

static xlink_status_t publish(void* context, const xlink_router_link_t* link,
                              uint64_t generation, const uint8_t* data,
                              uint16_t size, uint64_t expiry) {
    relay_t* relay = context;
    if (link == &s_links[PRIMARY] && relay->occupied) {
        ++relay->blocked;
        return XLINK_BUSY;
    }
    if (relay->outgoing.size) {
        return XLINK_BUSY;
    }
    if (size > sizeof(relay->outgoing.bytes) ||
        (link == &s_links[ALTERNATE] ? generation != REF_ALTERNATE_GENERATION
                                     : generation != 1)) {
        return XLINK_DENIED;
    }
    memcpy(relay->outgoing.bytes, data, size);
    relay->outgoing.size = size;
    relay->expires = expiry;
    return XLINK_OK;
}

static void report(void* context, uint32_t flow, uint8_t link, uint16_t node,
                   xlink_status_t status) {
    (void)flow;
    (void)node;
    relay_t* relay = context;
    relay->report = status;
    relay->report_link = link;
}

/* The operator supplies this exclusive, one-outstanding-record reference load
 * and finite per-frame service assumptions. The wall clock separately bounds
 * all I/O. Measured bus and driver bounds belong to product qualification. */
static xlink_status_t path_budget(bool classic, bool fifo_known,
                                  uint32_t host_handoff_us,
                                  xlink_transport_response_t* response) {
    const unsigned data_bytes =
        XLINK_TRANSPORT_CLASSIC_MTU - XLINK_TRANSPORT_SEGMENT_HEADER;
    const xlink_transport_demand_t demand = {
        .frame_us = classic ? 160U : 100U,
        .period_us = 10000,
        .deadline_us = 10000,
        .frame_count =
            classic ? (uint16_t)((ROBOT_RECORD_CAPACITY + data_bytes - 1U) /
                                 data_bytes)
                    : 1U};
    const xlink_transport_bounds_t bounds = {.lower_frame_us = demand.frame_us,
                                             .committed_frames = 1,
                                             .other_us = 400};
    xlink_status_t result = xlink_transport_admit(
        &demand, fifo_known ? &bounds : NULL, NULL, 0, response);
    if (result != XLINK_OK) {
        return result;
    }
    if (ROBOT_RPC_HANDOFF_SLOT_US >= ROBOT_RPC_LEG_US ||
        host_handoff_us > ROBOT_RPC_HANDOFF_SLOT_US ||
        response->total_us > ROBOT_RPC_HANDOFF_SLOT_US - host_handoff_us) {
        return XLINK_TIMEOUT;
    }
    return XLINK_OK;
}

static bool start(relay_t* relay) {
    xlink_transport_response_t primary;
    if (path_budget(false, true, ROBOT_HOST_HANDOFF_US, &primary) != XLINK_OK ||
        !ref_udp_open(&relay->host) || !ref_udp_open(&relay->primary)) {
        return false;
    }
    relay->slot = (xlink_router_slot_t){.data = relay->storage,
                                        .capacity = sizeof(relay->storage)};
    relay->states[HOST] =
        (xlink_router_link_state_t){.generation = 1, .up = true};
    relay->states[PRIMARY] = relay->states[HOST];
    relay->states[ALTERNATE] = (xlink_router_link_state_t){.generation = 1};
    relay->config = (xlink_router_config_t){.links = s_links,
                                            .link_states = relay->states,
                                            .flows = s_flows,
                                            .routes = s_routes,
                                            .slots = &relay->slot,
                                            .send = publish,
                                            .send_context = relay,
                                            .report = report,
                                            .report_context = relay,
                                            .retry_us = 1,
                                            .domain = ROBOT_DOMAIN,
                                            .link_count = LINKS,
                                            .flow_count = FLOWS,
                                            .route_count = sizeof(s_routes) /
                                                           sizeof(s_routes[0]),
                                            .slot_count = 1};
    relay->started = xlink_router_init(&relay->router, &relay->config,
                                       ref_now()) == XLINK_OK;
    return relay->started;
}

static bool stop(relay_t* relay) {
    /* The owner has stopped file and pipe admission. No worker may access the
     * router, transport queues or descriptors after this sequence returns. */
    bool ok = !relay->started ||
              xlink_router_stop(&relay->router, ref_now()) == XLINK_OK;
    ok = ref_can_close(&relay->can) && ok;
    ok = ref_pair_close(&relay->standby) && ok;
    ok = ref_pair_close(&relay->primary) && ok;
    return ref_pair_close(&relay->host) && ok;
}

static bool step(relay_t* relay) {
    size_t worked;
    relay->report = XLINK_NOT_FOUND;
    return xlink_router_step(&relay->router, ref_now(), 1, &worked) ==
               XLINK_OK &&
           worked == 1;
}

static xlink_status_t ingress(relay_t* relay, uint8_t link,
                              const ref_record_t* input, uint64_t deadline) {
    return xlink_router_ingress(&relay->router, link,
                                relay->states[link].generation, input->bytes,
                                input->size, deadline, ref_now());
}

static xlink_status_t admit_alternate(relay_t* relay, bool fifo_known,
                                      uint32_t host_handoff_us,
                                      xlink_transport_response_t* response) {
    xlink_status_t result =
        path_budget(relay->vcan != NULL, fifo_known, host_handoff_us, response);
    if (result != XLINK_OK) {
        return result;
    }
    if (!(relay->vcan ? ref_can_open(&relay->can, relay->vcan)
                      : ref_udp_open(&relay->standby))) {
        return XLINK_IO;
    }
    return xlink_router_set_link(&relay->router, ALTERNATE,
                                 REF_ALTERNATE_GENERATION, true, ref_now());
}

static bool cutover(relay_t* relay, const ref_record_t* request,
                    uint64_t deadline) {
    const uint8_t probe = 0x55;
    ref_record_t received;
    /* The one physical primary credit is held by an actual UDP link probe.
     * The owner returns that credit only after reading the peer socket. */
    relay->occupied =
        ref_udp_write(relay->primary.fd[0], &probe, 1) == XLINK_OK;
    if (!relay->occupied) {
        return false;
    }
    if (request &&
        (!ref_udp_transfer(&relay->host, 0, request, deadline, &received) ||
         ingress(relay, HOST, &received, deadline) != XLINK_OK ||
         ingress(relay, HOST, &received, deadline) != XLINK_BUSY ||
         !step(relay) || relay->blocked != 1 || relay->outgoing.size)) {
        return false;
    }
    if (!ref_wait(relay->primary.fd[1], POLLIN, deadline) ||
        ref_udp_read(relay->primary.fd[1], &received) != XLINK_OK ||
        received.size != 1 || received.bytes[0] != probe ||
        !ref_pair_close(&relay->primary) ||
        xlink_router_set_link(&relay->router, PRIMARY, 1, false, ref_now()) !=
            XLINK_OK) {
        return false;
    }
    relay->occupied = false;
    if (request && (!step(relay) || relay->report != XLINK_DENIED ||
                    relay->report_link != PRIMARY || relay->outgoing.size)) {
        return false;
    }
    xlink_transport_response_t response = {0};
    if (admit_alternate(relay, false, ROBOT_HOST_HANDOFF_US, &response) !=
            XLINK_UNSUPPORTED ||
        (request &&
         ingress(relay, HOST, request, deadline) != XLINK_NOT_FOUND) ||
        xlink_router_set_link(&relay->router, ALTERNATE, 1, true, ref_now()) !=
            XLINK_DENIED) {
        return false;
    }
    /* The candidate device segment fits 10 ms. A busy host has a finite
     * 8.8 ms handoff including cutover, which breaks the shared 9 ms leg. */
    if (admit_alternate(relay, true, 8800, &response) != XLINK_TIMEOUT ||
        !response.total_us || response.total_us > ROBOT_RPC_HANDOFF_SLOT_US ||
        relay->states[ALTERNATE].up) {
        return false;
    }
    /* A candidate may fit the lease but miss the fixed peer-dispatch slot.
     * The one-microsecond miss must leave the same generation closed. */
    uint32_t missed_slot_us =
        ROBOT_RPC_HANDOFF_SLOT_US - response.total_us + 1U;
    if (admit_alternate(relay, true, missed_slot_us, &response) !=
            XLINK_TIMEOUT ||
        relay->states[ALTERNATE].up ||
        (request &&
         ingress(relay, HOST, request, deadline) != XLINK_NOT_FOUND) ||
        admit_alternate(relay, true, ROBOT_HOST_HANDOFF_US, &response) !=
            XLINK_OK) {
        return false;
    }
    relay->switched = true;
    return fprintf(relay->trace,
                   "primary=udp backup=%s lost=%u unknown_fifo=1 readmitted=1 "
                   "busy=%u generation=%u over_budget=1 segment_us=%" PRIu32
                   " modeled_us=%" PRIu32 " missed_slot=1 slot_us=%u\n",
                   relay->vcan ? "vcan" : "udp", request ? 1U : 0U,
                   relay->blocked, REF_ALTERNATE_GENERATION, response.total_us,
                   response.total_us + ROBOT_HOST_HANDOFF_US,
                   (unsigned)ROBOT_RPC_HANDOFF_SLOT_US) > 0;
}

static bool device_link(relay_t* relay, unsigned source,
                        const ref_record_t* input, uint64_t deadline,
                        ref_record_t* output, unsigned* frames) {
    if (relay->vcan) {
        ref_can_lane_t* lane = &relay->can.lanes[source];
        if (!ref_can_transfer(lane, input, deadline, output)) {
            return false;
        }
        *frames = lane->frames;
        return true;
    }
    *frames = 1;
    return ref_udp_transfer(&relay->standby, source, input, deadline, output);
}

static bool route_record(relay_t* relay, const ref_record_t* input,
                         ref_record_t* output) {
    xlink_canonical_hop_t hop;
    if (xlink_canonical_inspect(input->bytes, input->size, &hop) != XLINK_OK) {
        return false;
    }
    /* The harness selects the originating peer. Router ingress below is
     * bound to the receiving socket and its generation on each direction. */
    bool request = hop.kind == XLINK_CANONICAL_REQUEST;
    uint64_t now = ref_now();
    if (now > UINT64_MAX - REF_IO_LIMIT_US) {
        return false;
    }
    uint64_t deadline = now + REF_IO_LIMIT_US;
    if (!relay->switched && !cutover(relay, request ? input : NULL, deadline)) {
        return false;
    }
    /* The host reoffers its still-live original datagram once after cutover.
     * Only its M4 client can later retry a transaction after losing a reply. */
    ref_record_t received;
    unsigned frames = 0;
    if (!(request
              ? ref_udp_transfer(&relay->host, 0, input, deadline, &received)
              : device_link(relay, 1, input, deadline, &received, &frames)) ||
        ingress(relay, request ? HOST : ALTERNATE, &received, deadline) !=
            XLINK_OK ||
        !step(relay) || relay->report != XLINK_OK ||
        relay->report_link != (request ? ALTERNATE : HOST)) {
        return false;
    }
    if (!(request ? device_link(relay, 0, &relay->outgoing, relay->expires,
                                output, &frames)
                  : ref_udp_transfer(&relay->host, 1, &relay->outgoing,
                                     relay->expires, output))) {
        return false;
    }
    relay->outgoing.size = 0;
    xlink_canonical_hop_t forwarded;
    if (!frames ||
        xlink_canonical_inspect(output->bytes, output->size, &forwarded) !=
            XLINK_OK ||
        forwarded.remaining_hops + 1U != hop.remaining_hops ||
        output->size != input->size ||
        memcmp(output->bytes + 1, input->bytes + 1, input->size - 5U) != 0) {
        return false;
    }
    ++relay->records;
    const char* alternate = relay->vcan ? "vcan" : "udp";
    return fprintf(relay->trace,
                   "direction=%s ingress=%s egress=%s frames=%u hop=%u->%u\n",
                   request ? "host-device" : "device-host",
                   request ? "udp" : alternate, request ? alternate : "udp",
                   frames, (unsigned)hop.remaining_hops,
                   (unsigned)forwarded.remaining_hops) > 0;
}

int main(int argc, char* argv[]) {
    const char* vcan = NULL;
    if (argc >= 3 && strcmp(argv[1], "--vcan") == 0) {
        vcan = argv[2];
        argc -= 2;
        argv += 2;
    }
    bool session = argc == 2 && strcmp(argv[1], "session") == 0;
    if (!session && argc != 3) {
        fputs("usage: xlink_ref_relay [--vcan IFACE] INPUT OUTPUT | session\n",
              stderr);
        return 2;
    }
    /* A closed downstream fixture pipe reports an I/O error to the owner so
     * the same transport drain runs after success and after disconnection. */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        return 1;
    }
    relay_t relay = {.host = {{-1, -1}},
                     .primary = {{-1, -1}},
                     .standby = {{-1, -1}},
                     .can.pair = {{-1, -1}},
                     .vcan = vcan,
                     .trace = session ? stderr : stdout};
    bool ok = start(&relay);
    ref_record_t input, output;
    while (ok) {
        size_t size;
        if (session) {
            int result = robot_read_record(stdin, input.bytes,
                                           sizeof(input.bytes), &size);
            if (result != 1) {
                ok = result == 0;
                break;
            }
        } else if (!robot_read_file(argv[1], input.bytes, sizeof(input.bytes),
                                    &size)) {
            ok = false;
            break;
        }
        input.size = (uint16_t)size;
        ok = route_record(&relay, &input, &output) &&
             (session ? robot_write_record(stdout, output.bytes, output.size)
                      : robot_write_file(argv[2], output.bytes, output.size));
        if (!session) {
            break;
        }
    }
    ok = stop(&relay) && ok;
    if (ok) {
        fprintf(relay.trace, "relay_records=%u drained=1\n", relay.records);
    } else {
        fputs("relay rejected a record or link operation\n", stderr);
    }
    return ok ? 0 : 1;
}
