/**
 * \file            router.c
 * \brief           Exercise one trusted hop and bounded group distribution
 * \author          X-Gen Lab
 * \version         2.2.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <string.h>
#include <xlink/network/router.h>

/* M0 one-router ingress and its group form with an independently calculated
 * inner CRC. In each case the first byte and outer CRC are the only mutable
 * fields. Both records carry the same source, destination number and payload.
 */
static const uint8_t s_unicast[] = {
    0x01, 0xa1, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x85, 0xff, 0x2d, 0x00, 0x81,
    0xaa, 0x86, 0xf3, 0x0a, 0x0a, 0xe3, 0x22,
};
static const uint8_t s_group[] = {
    0x01, 0xa7, 0x00, 0x01, 0x26, 0x04, 0x00, 0x01, 0x01, 0x02, 0x01,
    0x40, 0x00, 0x41, 0x00, 0x01, 0x00, 0x81, 0x14, 0x07, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x04, 0x03, 0x02, 0x01, 0x85, 0xff, 0x2d, 0x00, 0x03,
    0x50, 0xaf, 0xd0, 0x0a, 0x0a, 0xe3, 0x22,
};
static const uint8_t s_egress_crc[] = {0x56, 0x0d, 0xeb, 0x6d};
static xlink_router_t s_router;
static uint8_t s_buffers[2][sizeof(s_unicast)];
static uint8_t s_unicast_offers, s_group_offers, s_local_adoptions;

static xlink_status_t offer(void* context, const xlink_router_link_t* link,
                            uint64_t generation, const uint8_t* bytes,
                            uint16_t size, uint64_t deadline_us) {
    (void)context;
    if (link->interface_id != 2 || link->peer != 2 || generation != 2 ||
        size != sizeof(s_unicast) || bytes[0] != 0 ||
        memcmp(bytes + size - sizeof(s_egress_crc), s_egress_crc,
               sizeof(s_egress_crc))) {
        return XLINK_IO;
    }
    switch (bytes[1]) {
        case XLINK_CANONICAL_SAMPLE:
            if (deadline_us != 10U ||
                memcmp(bytes + 1, s_unicast + 1, size - 5U)) {
                return XLINK_IO;
            }
            return ++s_unicast_offers == 1U ? XLINK_BUSY : XLINK_OK;
        case XLINK_CANONICAL_GROUP_SAMPLE:
            if (deadline_us != 14U ||
                memcmp(bytes + 1, s_group + 1, size - 5U)) {
                return XLINK_IO;
            }
            ++s_group_offers;
            return XLINK_OK;
        default:
            return XLINK_IO;
    }
}

static xlink_status_t
local(void* context, const xlink_canonical_record_t* record, uint64_t now_us) {
    (void)context;
    if (record->kind != XLINK_CANONICAL_GROUP_SAMPLE ||
        record->destination != 0x0102 || record->destination_endpoint != 0x41 ||
        record->source_generation != 7 || record->target_generation != 9 ||
        record->identity.sequence != UINT32_C(0x01020304) ||
        record->payload_size != 4 || record->payload[0] != 0x85 ||
        now_us != 4) {
        return XLINK_IO;
    }
    ++s_local_adoptions;
    return XLINK_OK;
}

static const xlink_router_link_t s_links[] = {
    {.interface_id = 1,
     .peer = 1,
     .max_record = sizeof(s_unicast),
     .trusted = true},
    {.interface_id = 2,
     .peer = 2,
     .max_record = sizeof(s_unicast),
     .trusted = true},
};
static xlink_router_link_state_t s_states[] = {
    {.generation = 1, .up = true},
    {.generation = 2, .up = true},
};
static xlink_router_node_t s_node = {
    .accept = local,
    .generation = 7,
    .node = 0x0103,
    .active = true,
};
static const xlink_router_flow_t s_flows[] = {
    {.source_generation = 7,
     .id = 1,
     .ingress = 1,
     .max_residence_us = 10,
     .source = 0x0101,
     .source_endpoint = 0x40,
     .destination_first = 0x0102,
     .destination_last = 0x0102,
     .destination_endpoint = 0x41,
     .max_record = sizeof(s_unicast),
     .kind = XLINK_CANONICAL_SAMPLE,
     .traffic_class = 1,
     .requirements = XLINK_TRANSPORT_TRUSTED_LINK},
    {.source_generation = 7,
     .id = 2,
     .ingress = 1,
     .max_residence_us = 10,
     .source = 0x0101,
     .source_endpoint = 0x40,
     .destination_first = 0x0102,
     .destination_last = 0x0102,
     .destination_endpoint = 0x41,
     .max_record = sizeof(s_group),
     .kind = XLINK_CANONICAL_GROUP_SAMPLE,
     .traffic_class = 1,
     .requirements = XLINK_TRANSPORT_TRUSTED_LINK},
};
static const xlink_router_route_t s_route = {
    .first = 0x0102,
    .last = 0x0102,
    .id = 1,
    .flow = 0,
    .link = 1,
};
static const xlink_router_branch_t s_branches[] = {
    {.link = 1},
    {.link = XLINK_ROUTER_LOCAL, .node = 0x0103},
};
static const xlink_router_group_t s_tree = {
    .branches = s_branches,
    .generation = 9,
    .residence_us = 20,
    .flow = 1,
    .branch_count = 2,
};
static xlink_router_seen_t s_seen;
static xlink_router_slot_t s_slots[] = {
    {.data = s_buffers[0], .capacity = sizeof(s_buffers[0])},
    {.data = s_buffers[1], .capacity = sizeof(s_buffers[1])},
};
static const xlink_router_config_t s_deployment = {
    .links = s_links,
    .link_states = s_states,
    .nodes = &s_node,
    .flows = s_flows,
    .routes = &s_route,
    .groups = &s_tree,
    .slots = s_slots,
    .seen = &s_seen,
    .send = offer,
    .retry_us = 4,
    .domain = 1,
    .link_count = 2,
    .node_count = 1,
    .flow_count = 2,
    .route_count = 1,
    .group_count = 1,
    .slot_count = 2,
    .seen_count = 1,
};

int main(void) {
    size_t worked;
    uint64_t wake;
    if (xlink_router_init(&s_router, &s_deployment, 0) != XLINK_OK ||
        xlink_router_ingress(&s_router, 0, 1, s_unicast, sizeof(s_unicast), 20,
                             0) != XLINK_OK ||
        xlink_router_step(&s_router, 0, 1, &worked) != XLINK_OK ||
        worked != 1 || s_unicast_offers != 1 ||
        !xlink_router_next(&s_router, 0, &wake) || wake != 4) {
        return 1;
    }
    if (xlink_router_ingress(&s_router, 0, 1, s_group, sizeof(s_group), 20,
                             1) != XLINK_BUSY ||
        xlink_router_step(&s_router, 1, 2, &worked) != XLINK_OK || worked ||
        s_group_offers || s_local_adoptions) {
        return 2;
    }
    if (xlink_router_step(&s_router, 4, 1, &worked) != XLINK_OK ||
        worked != 1 || s_unicast_offers != 2 ||
        xlink_router_ingress(&s_router, 0, 1, s_group, sizeof(s_group), 20,
                             4) != XLINK_OK ||
        xlink_router_step(&s_router, 4, 2, &worked) != XLINK_OK ||
        worked != 2 || s_group_offers != 1 || s_local_adoptions != 1) {
        return 3;
    }
    if (xlink_router_ingress(&s_router, 0, 1, s_group, sizeof(s_group), 20,
                             5) != XLINK_DUPLICATE ||
        xlink_router_step(&s_router, 5, 2, &worked) != XLINK_OK || worked ||
        xlink_router_stop(&s_router, 5) != XLINK_OK) {
        return 4;
    }
    return 0;
}
