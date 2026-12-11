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

#if XLINK_DEPLOYED_WORKER
#include <inttypes.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif

extern const xlink_config_t console_config;

typedef struct {
    const xlink_generated_flow_t* plan;
    uint64_t expiry;
    uint8_t bytes[96];
    size_t size;
#if XLINK_DEPLOYED_WORKER
    bool received;
#endif
} handoff_t;

static handoff_t s_mailbox[2];
static uint64_t s_now = 100;
static xlink_delivery_token_t s_received;
static unsigned s_adoptions, s_writes, s_completions;
static uint16_t s_limit;
static bool s_success;

#if XLINK_DEPLOYED_WORKER
enum { MAX_LINKS = 8 };

extern const xlink_deployment_t console_system;

typedef struct {
    uint16_t link;
    int socket[2];
} deployed_link_t;

static deployed_link_t s_links[MAX_LINKS];
static size_t s_link_count;
static uint64_t s_progress[4];

static uint64_t monotonic_us(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        exit(EXIT_FAILURE);
    }
    return (uint64_t)now.tv_sec * 1000000U + (uint64_t)now.tv_nsec / 1000U;
}

static int link_socket(uint16_t link, unsigned side) {
    for (size_t i = 0; i < s_link_count; ++i) {
        if (s_links[i].link == link) {
            return s_links[i].socket[side];
        }
    }
    return -1;
}
#endif

uint64_t example_clock(void* context) {
    (void)context;
#if XLINK_DEPLOYED_WORKER
    return monotonic_us();
#else
    return s_now;
#endif
}

#if XLINK_DEPLOYED_WORKER
bool example_idle(void* context, uint64_t now, xlink_exec_window_t* window) {
    (void)context;
    (void)now;
    (void)window;
    return false;
}

xlink_status_t example_unused(void* context, uint64_t now) {
    (void)context;
    (void)now;
    return XLINK_NOT_FOUND;
}
#endif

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
#if XLINK_DEPLOYED_WORKER
            unsigned side =
                hop->from_role == XLINK_CONFIG_ROLE_console ? 1U : 0U;
            if (send(link_socket(hop->link, side), mailbox->bytes, written,
                     MSG_DONTWAIT) != (ssize_t)written) {
                return XLINK_IO;
            }
            mailbox->received = false;
#endif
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
#if XLINK_DEPLOYED_WORKER
    if (!mailbox->received) {
        const xlink_generated_hop_t* hop = &f->hops[0];
        unsigned side = hop->to_role == XLINK_CONFIG_ROLE_console ? 1U : 0U;
        if (recv(link_socket(hop->link, side), mailbox->bytes,
                 sizeof(mailbox->bytes),
                 MSG_DONTWAIT) != (ssize_t)mailbox->size) {
            return XLINK_IO;
        }
        mailbox->received = true;
    }
#endif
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
#if XLINK_DEPLOYED_WORKER
        ++s_progress[flow->id == XLINK_FLOW_LOCAL_SPEED ? 0 : 1];
#endif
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
#if XLINK_DEPLOYED_WORKER
        ++s_progress[2];
#endif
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
#if XLINK_DEPLOYED_WORKER
    if (s_success) {
        ++s_progress[3];
    }
#endif
}

#if !XLINK_DEPLOYED_WORKER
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
#else
static const xlink_generated_flow_t* deployed_flow(uint32_t id) {
    for (size_t i = 0; i < xlink_generated_flow_count; ++i) {
        if (xlink_generated_flows[i].id == id) {
            return &xlink_generated_flows[i];
        }
    }
    return NULL;
}

static bool open_paths(const xlink_generated_flow_t* const* flows) {
    for (size_t i = 0; i < 4U; ++i) {
        const xlink_generated_flow_t* flow = flows[i];
        if (!flow || !flow->period_us || !flow->deadline_us ||
            flow->hop_count != (i != 0)) {
            return false;
        }
        if (flow->hop_count) {
            const xlink_generated_hop_t* hop = &flow->hops[0];
            unsigned source = i == 3U ? XLINK_CONFIG_ROLE_console
                                      : XLINK_CONFIG_ROLE_controller;
            unsigned target = i == 3U ? XLINK_CONFIG_ROLE_controller
                                      : XLINK_CONFIG_ROLE_console;
            if (hop->from_role != source || hop->to_role != target ||
                (hop->mode != XLINK_HOP_CLASSIC && hop->mode != XLINK_HOP_FD &&
                 hop->mode != XLINK_HOP_COMPACT)) {
                return false;
            }
        }
        if (flow->hop_count && link_socket(flow->hops[0].link, 0) < 0) {
            if (s_link_count == MAX_LINKS ||
                socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0,
                           s_links[s_link_count].socket) != 0) {
                return false;
            }
            s_links[s_link_count++].link = flow->hops[0].link;
        }
    }
    return true;
}

static void startup(const xlink_generated_flow_t* const* flows) {
    printf("{\"system_ir_sha256\":\"%s\",\"scenario\":\"%s\","
           "\"roles\":{\"console\":%" PRIu64 ",\"controller\":%" PRIu64
           "},\"paths\":{",
           XLINK_FABRIC_SYSTEM_IR_SHA256, XLINK_FABRIC_SCENARIO,
           console_system.generation, xlink_generated_system.generation);
    for (size_t i = 0; i < 4U; ++i) {
        const xlink_generated_flow_t* flow = flows[i];
        printf("%s\"%" PRIu32 "\":[", i ? "," : "", flow->id);
        if (flow->hop_count) {
            printf("%u", (unsigned)flow->hops[0].link);
        }
        printf("]");
    }
    puts("}}");
    fflush(stdout);
}

static bool serve(xlink_t* controller, xlink_t* console,
                  const xlink_generated_flow_t* const* flows,
                  const uint8_t* velocity, const uint8_t* setting) {
    const uint64_t initial = monotonic_us();
    uint64_t next[3] = {initial, initial, initial};
    uint64_t submitted = 0, replied = 0, stop_by = 0;
    struct pollfd command = {.fd = STDIN_FILENO, .events = POLLIN};
    for (;;) {
        s_now = monotonic_us();
        for (size_t i = 0; !stop_by && i < 3U; ++i) {
            if (s_now < next[i]) {
                continue;
            }
            xlink_delivery_token_t token;
            const xlink_generated_flow_t* flow = flows[i];
            uint32_t age =
                flow->lifetime_us && flow->lifetime_us < flow->deadline_us
                    ? flow->lifetime_us
                    : flow->deadline_us;
            const xlink_status_t status =
                i == 2U ? xlink_rpc_call(controller, flow->id, setting,
                                         XLINK_SCHEMA_SETTING_BYTES,
                                         s_now + age, &token)
                        : xlink_publish_until(controller, flow->id, velocity,
                                              XLINK_SCHEMA_VELOCITY_BYTES,
                                              s_now + age);
            if (status != XLINK_OK && status != XLINK_BUSY) {
                return false;
            }
            if (status == XLINK_OK) {
                /* Skip elapsed releases without issuing a burst. The observer
                 * checks throughput. */
                next[i] += ((s_now - next[i]) / flow->period_us + 1U) *
                           flow->period_us;
                submitted += i == 2U;
            }
        }
        size_t work;
        if (xlink_step(controller, 8U, &work) != XLINK_OK ||
            (s_mailbox[1].size &&
             ingress(console, &s_mailbox[1]) != XLINK_OK) ||
            xlink_step(console, 8U, &work) != XLINK_OK) {
            return false;
        }
        if (replied != s_progress[2]) {
            if (s_limit != 1200 ||
                xlink_rpc_reply(console, flows[2]->target.node, s_received, 0U,
                                setting,
                                XLINK_SCHEMA_SETTING_BYTES) != XLINK_OK) {
                return false;
            }
            ++replied;
        }
        if (s_mailbox[0].size &&
            (ingress(controller, &s_mailbox[0]) != XLINK_OK || !s_success)) {
            return false;
        }
        if (stop_by) {
            if (!s_mailbox[0].size && !s_mailbox[1].size &&
                submitted == s_progress[3]) {
                return xlink_deinit(controller) == XLINK_OK &&
                       xlink_deinit(console) == XLINK_OK;
            }
            if (s_now >= stop_by) {
                return false;
            }
        }
        const int ready = poll(&command, 1, 1);
        if (ready < 0 || command.revents & (POLLERR | POLLNVAL)) {
            return false;
        }
        if (ready) {
            char action[16];
            if (!fgets(action, sizeof(action), stdin)) {
                return false;
            }
            if (!strcmp(action, "stop\n")) {
                stop_by = s_now + flows[2]->deadline_us;
                command.fd = -1;
                continue;
            }
            if (strcmp(action, "step\n")) {
                return false;
            }
            printf("{");
            for (size_t i = 0; i < 4U; ++i) {
                printf("%s\"%" PRIu32 "\":%" PRIu64, i ? "," : "", flows[i]->id,
                       s_progress[i]);
            }
            puts("}");
            fflush(stdout);
        }
    }
}

int main(int argc, char** argv) {
    xlink_t controller = {0}, console = {0};
    const xlink_generated_flow_t* const flows[] = {
        deployed_flow(XLINK_FLOW_LOCAL_SPEED),
        deployed_flow(XLINK_FLOW_DISPLAY_SPEED),
        deployed_flow(XLINK_FLOW_SET_LIMIT),
        deployed_flow(XLINK_FLOW_SET_LIMIT_REPLY)};
    const xlink_schema_velocity_t velocity = {.linear = -123, .angular = 45};
    const xlink_schema_setting_t setting = {.limit = 1200};
    uint8_t sample[XLINK_SCHEMA_VELOCITY_BYTES],
        request[XLINK_SCHEMA_SETTING_BYTES];
    if (argc != 3 || strcmp(argv[2], XLINK_FABRIC_SCENARIO) ||
        xlink_generated_flow_count != sizeof(flows) / sizeof(flows[0]) ||
        !open_paths(flows) ||
        xlink_schema_velocity_encode(sample, sizeof(sample), &velocity) !=
            XLINK_OK ||
        xlink_schema_setting_encode(request, sizeof(request), &setting) !=
            XLINK_OK ||
        xlink_init(&controller, &xlink_generated_config) != XLINK_OK ||
        xlink_init(&console, &console_config) != XLINK_OK) {
        return EXIT_FAILURE;
    }
    startup(flows);
    const bool ran = serve(&controller, &console, flows, sample, request);
    for (size_t i = 0; i < s_link_count; ++i) {
        close(s_links[i].socket[0]);
        close(s_links[i].socket[1]);
    }
    return ran ? EXIT_SUCCESS : EXIT_FAILURE;
}
#endif
