/**
 * \file            control.c
 * \brief           Protected configuration recovery over Linux UDP
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _DEFAULT_SOURCE
#include <arpa/inet.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xlink/ports/linux/fabric_configuration.h>
#include <xlink/ports/linux/record_io.h>
#include <xlink/ports/linux/security.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            exit(1);                                                           \
        }                                                                      \
    } while (0)

enum { AUTHORITY = 17, CAPACITY = 256, MEMBERS = 2 };

static uint64_t s_authority_expiry;

static uint64_t clock_us(void) {
    struct timespec now;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * UINT64_C(1000000) +
           (uint64_t)now.tv_nsec / 1000U;
}

static xlink_status_t sample_time(void* context, uint64_t* time_us) {
    (void)context;
    *time_us = clock_us();
    return XLINK_OK;
}

typedef struct {
    xlink_linux_configuration_journal_t slot;
    xlink_fabric_configuration_journal_t api;
} journal_t;

static void provision(journal_t* journal, int root, uint32_t member) {
    char name[32];
    CHECK(snprintf(name, sizeof(name), "owner-%" PRIu32, member) > 0);
    CHECK(mkdirat(root, name, 0700) == 0);
    const int dir = openat(root, name, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    CHECK(dir >= 0);
    journal->slot = (xlink_linux_configuration_journal_t){
        .directory_fd = dir, .authority = AUTHORITY, .participant = member};
    CHECK(xlink_linux_configuration_journal_provision(&journal->slot) ==
          XLINK_OK);
    journal->api = (xlink_fabric_configuration_journal_t){
        .read = xlink_linux_configuration_journal_read,
        .compare_store = xlink_linux_configuration_journal_compare_store,
        .context = &journal->slot};
}

typedef struct {
    xlink_linux_aead_t aead;
    xlink_security_counter_config_t counter_config;
    xlink_security_direction_t binding;
    xlink_security_counter_t counter;
    xlink_security_tx_t tx;
    xlink_security_rx_t rx;
    uint64_t serial;
} direction_t;

static void direction_init(direction_t* route, int* directory, uint16_t from,
                           uint16_t to, uint32_t principal) {
    uint8_t key[32];
    CHECK(getentropy(key, sizeof(key)) == 0);
    route->counter_config = (xlink_security_counter_config_t){
        .reserve = xlink_linux_counter_reserve,
        .context = directory,
        .nonce_prefix = 1,
        .lease_size = 8};
    CHECK(xlink_linux_aead_init(&route->aead, key,
                                route->counter_config.key_namespace) ==
          XLINK_OK);
    explicit_bzero(key, sizeof(key));
    CHECK(xlink_linux_counter_provision(*directory,
                                        route->counter_config.key_namespace, 1,
                                        0) == XLINK_OK);
    route->binding = (xlink_security_direction_t){.aead = &xlink_linux_aead_ops,
                                                  .key_context = &route->aead,
                                                  .source_generation = 1,
                                                  .target_generation = 1,
                                                  .subject = principal,
                                                  .association = principal,
                                                  .nonce_prefix = 1,
                                                  .domain = 1,
                                                  .source = from,
                                                  .destination = to,
                                                  .source_endpoint = 1,
                                                  .destination_endpoint = 1,
                                                  .max_record = CAPACITY,
                                                  .kind = XLINK_CANONICAL_EVENT,
                                                  .traffic_class = 2,
                                                  .scope = XLINK_PROTECTED_END};
    memcpy(route->binding.key_namespace, route->counter_config.key_namespace,
           sizeof(route->binding.key_namespace));
    CHECK(xlink_security_counter_init(&route->counter,
                                      &route->counter_config) == XLINK_OK);
    CHECK(xlink_security_tx_init(&route->tx, &route->binding,
                                 &route->counter) == XLINK_OK);
    CHECK(xlink_security_rx_init(&route->rx, &route->binding, 8) == XLINK_OK);
    CHECK(xlink_security_rx_enable(&route->rx, 0) == XLINK_OK);
}

static void direction_close(direction_t* route) {
    CHECK(xlink_security_tx_close(&route->tx) == XLINK_OK);
    CHECK(xlink_security_rx_close(&route->rx) == XLINK_OK);
    xlink_linux_aead_close(&route->aead);
}

typedef struct {
    xlink_fabric_configuration_message_t message;
    uint32_t principal;
} received_t;

static xlink_status_t receive(void* context,
                              const xlink_canonical_record_t* record,
                              const xlink_security_evidence_t* evidence) {
    received_t* out = context;
    if (evidence->scope != XLINK_PROTECTED_END) {
        return XLINK_DENIED;
    }
    const xlink_status_t status = xlink_fabric_configuration_decode(
        record->payload, record->payload_size, &out->message);
    if (status == XLINK_OK) {
        out->principal = evidence->subject;
    }
    return status;
}

static received_t
transfer(direction_t* route, int tx, int rx,
         const xlink_fabric_configuration_message_t* message) {
    uint8_t body[XLINK_FABRIC_CONFIGURATION_MESSAGE_SIZE], plain[CAPACITY];
    uint8_t wire[CAPACITY], scratch[CAPACITY];
    size_t plain_size, wire_size;
    CHECK(xlink_fabric_configuration_encode(message, body, sizeof(body)) ==
          XLINK_OK);
    const xlink_canonical_record_t record = {
        .source_generation = 1,
        .target_generation = 1,
        .identity.event.message_id = ++route->serial,
        .payload = body,
        .payload_size = sizeof(body),
        .domain = 1,
        .source = route->binding.source,
        .destination = route->binding.destination,
        .source_endpoint = 1,
        .destination_endpoint = 1,
        .kind = XLINK_CANONICAL_EVENT,
        .traffic_class = 2};
    CHECK(xlink_canonical_encode(&record, plain, sizeof(plain), &plain_size) ==
          XLINK_OK);
    CHECK(xlink_security_seal(&route->tx, plain, plain_size, NULL, wire,
                              sizeof(wire), &wire_size) == XLINK_OK);
    CHECK(xlink_linux_udp_write(&tx, wire, (uint16_t)wire_size) == XLINK_OK);
    struct pollfd ready = {.fd = rx, .events = POLLIN};
    CHECK(poll(&ready, 1, 1000) == 1 && (ready.revents & POLLIN));
    uint16_t captured;
    CHECK(xlink_linux_udp_read(&rx, wire, sizeof(wire), &captured) == XLINK_OK);
    received_t result = {0};
    CHECK(xlink_security_open(&route->rx, wire, captured, scratch,
                              sizeof(scratch), receive, &result) == XLINK_OK);
    return result;
}

static void connect_pair(int fds[2]) {
    struct sockaddr_in addr[2] = {
        {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)},
        {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)}};
    for (size_t i = 0; i < 2; ++i) {
        fds[i] = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        socklen_t size = sizeof(addr[i]);
        CHECK(fds[i] >= 0 &&
              bind(fds[i], (const struct sockaddr*)&addr[i], size) == 0);
        CHECK(getsockname(fds[i], (struct sockaddr*)&addr[i], &size) == 0);
    }
    for (size_t i = 0; i < 2; ++i) {
        CHECK(connect(fds[i], (const struct sockaddr*)&addr[1U - i],
                      sizeof(addr[0])) == 0);
        CHECK(xlink_linux_udp_prepare(fds[i]) == XLINK_OK);
    }
}

typedef struct {
    uint64_t installed;
    uint8_t installed_digest[XLINK_FABRIC_PLAN_DIGEST_SIZE];
    unsigned changes;
    bool closed;
    bool reserved;
    bool fenced;
} local_state_t;

static xlink_status_t authorize(void* context,
                                const xlink_fabric_configuration_plan_t* plan,
                                uint64_t now_us) {
    (void)context;
    return plan->id.authority == AUTHORITY && now_us < s_authority_expiry
               ? XLINK_OK
               : XLINK_DENIED;
}

static xlink_status_t reserve(void* context,
                              const xlink_fabric_configuration_plan_t* plan,
                              uint64_t now_us) {
    local_state_t* local = context;
    (void)now_us;
    if (local->installed != plan->id.base_revision &&
        local->installed != plan->id.target_revision) {
        return XLINK_DENIED;
    }
    local->reserved = true;
    return XLINK_OK;
}

static void close_gate(void* context,
                       const xlink_fabric_configuration_plan_t* plan) {
    (void)plan;
    ((local_state_t*)context)->closed = true;
}

static xlink_status_t drain(void* context,
                            const xlink_fabric_configuration_plan_t* plan,
                            uint64_t now_us) {
    local_state_t* local = context;
    (void)plan;
    (void)now_us;
    if (!local->closed) {
        return XLINK_DENIED;
    }
    local->fenced = true;
    return XLINK_OK;
}

static xlink_status_t select_revision(local_state_t* local, uint64_t revision) {
    if (!local->closed || !local->fenced) {
        return XLINK_DENIED;
    }
    if (local->installed != revision) {
        local->installed = revision;
        ++local->changes;
    }
    return XLINK_OK;
}

static xlink_status_t install(void* context,
                              const xlink_fabric_configuration_plan_t* plan,
                              uint64_t now_us) {
    (void)now_us;
    local_state_t* local = context;
    if (!local->reserved) {
        return XLINK_DENIED;
    }
    const xlink_status_t status =
        select_revision(local, plan->id.target_revision);
    if (status == XLINK_OK) {
        memcpy(local->installed_digest, plan->id.digest,
               sizeof(local->installed_digest));
    }
    return status;
}

static xlink_status_t restore(void* context,
                              const xlink_fabric_configuration_plan_t* plan,
                              uint64_t now_us) {
    (void)now_us;
    return select_revision(context, plan->id.base_revision);
}

static xlink_status_t verify(void* context,
                             const xlink_fabric_configuration_plan_t* plan,
                             uint64_t revision, uint64_t now_us) {
    const local_state_t* local = context;
    (void)now_us;
    if (local->installed != revision) {
        return XLINK_DENIED;
    }
    const bool target_verified =
        local->fenced && memcmp(local->installed_digest, plan->id.digest,
                                sizeof(local->installed_digest)) == 0;
    return (revision == plan->id.base_revision || target_verified)
               ? XLINK_OK
               : XLINK_DENIED;
}

static xlink_status_t open_gate(void* context,
                                const xlink_fabric_configuration_plan_t* plan,
                                uint64_t revision, uint64_t now_us) {
    if (revision == plan->id.target_revision &&
        authorize(context, plan, clock_us()) != XLINK_OK) {
        return XLINK_DENIED;
    }
    const xlink_status_t status = verify(context, plan, revision, now_us);
    if (status == XLINK_OK) {
        ((local_state_t*)context)->closed = false;
    }
    return status;
}

typedef struct {
    journal_t journal;
    direction_t command;
    direction_t report;
    local_state_t live;
    xlink_fabric_participant_ops_t ops;
    xlink_fabric_participant_config_t config;
    xlink_fabric_participant_t state;
    int fds[2];
} participant_t;

static void bind_all(xlink_fabric_coordinator_t* coordinator,
                     const xlink_fabric_configuration_member_t* members) {
    for (size_t i = 0; i < MEMBERS; ++i) {
        CHECK(xlink_fabric_coordinator_bind(coordinator, members[i].participant,
                                            members[i].principal, 1,
                                            clock_us()) == XLINK_OK);
    }
}

static void exchange(xlink_fabric_coordinator_t* coordinator,
                     participant_t* peer, uint8_t step, bool lose_report) {
    xlink_fabric_configuration_message_t command, reply;
    CHECK(xlink_fabric_coordinator_next(coordinator, peer->config.participant,
                                        clock_us(), &command) == XLINK_OK);
    CHECK(command.step == step);
    const received_t received =
        transfer(&peer->command, peer->fds[0], peer->fds[1], &command);
    CHECK(xlink_fabric_participant_apply(&peer->state, received.principal,
                                         &received.message, clock_us(),
                                         &reply) == XLINK_OK);
    if (!lose_report) {
        const received_t response =
            transfer(&peer->report, peer->fds[1], peer->fds[0], &reply);
        CHECK(xlink_fabric_coordinator_report(coordinator, response.principal,
                                              &response.message,
                                              clock_us()) == XLINK_OK);
    }
}

static void run(int root, const xlink_fabric_configuration_plan_t* plan) {
    s_authority_expiry = clock_us() + UINT64_C(10000000);
    journal_t journal;
    provision(&journal, root, 0);
    const xlink_fabric_coordinator_config_t config = {
        .plan = plan, .journal = &journal.api, .authorize = authorize};
    xlink_fabric_coordinator_t coordinator = {0};
    xlink_fabric_configuration_progress_t progress[MEMBERS];
    CHECK(xlink_fabric_coordinator_init(&coordinator, &config, progress,
                                        MEMBERS, clock_us()) == XLINK_OK);
    bind_all(&coordinator, plan->members);

    participant_t peers[MEMBERS] = {0};
    for (size_t i = 0; i < MEMBERS; ++i) {
        participant_t* p = &peers[i];
        uint32_t id = plan->members[i].participant;
        provision(&p->journal, root, id);
        connect_pair(p->fds);
        direction_init(&p->command, &root, 1, (uint16_t)id, AUTHORITY);
        direction_init(&p->report, &root, (uint16_t)id, 1,
                       (uint32_t)plan->members[i].principal);
        p->live.installed = plan->id.base_revision;
        p->live.closed = true;
        p->ops = (xlink_fabric_participant_ops_t){.authorize = authorize,
                                                  .prepare = reserve,
                                                  .close = close_gate,
                                                  .drain = drain,
                                                  .install = install,
                                                  .restore = restore,
                                                  .verify = verify,
                                                  .open = open_gate,
                                                  .current_time = sample_time,
                                                  .context = &p->live};
        p->config =
            (xlink_fabric_participant_config_t){.plan = plan,
                                                .journal = &p->journal.api,
                                                .ops = &p->ops,
                                                .generation = 1,
                                                .participant = id};
        CHECK(xlink_fabric_participant_init(&p->state, &p->config,
                                            clock_us()) == XLINK_OK);
    }

    exchange(&coordinator, &peers[0], XLINK_FABRIC_PREPARE, true);
    exchange(&coordinator, &peers[1], XLINK_FABRIC_PREPARE, false);
    CHECK(xlink_fabric_coordinator_advance(&coordinator, clock_us()) ==
          XLINK_BUSY);
    exchange(&coordinator, &peers[0], XLINK_FABRIC_PREPARE, false);
    CHECK(xlink_fabric_coordinator_advance(&coordinator, clock_us()) ==
          XLINK_BUSY);
    for (size_t i = 0; i < MEMBERS; ++i) {
        exchange(&coordinator, &peers[i], XLINK_FABRIC_QUIESCE, false);
        CHECK(peers[i].live.closed && peers[i].live.fenced);
    }
    CHECK(xlink_fabric_coordinator_advance(&coordinator, clock_us()) ==
          XLINK_OK);
    exchange(&coordinator, &peers[0], XLINK_FABRIC_INSTALL, false);
    CHECK(xlink_fabric_coordinator_advance(&coordinator, clock_us()) ==
          XLINK_BUSY);
    CHECK(peers[0].live.closed && peers[1].live.closed &&
          peers[0].live.changes == 1 &&
          peers[1].live.installed == plan->id.base_revision);

    coordinator = (xlink_fabric_coordinator_t){0};
    CHECK(xlink_fabric_coordinator_init(&coordinator, &config, progress,
                                        MEMBERS, clock_us()) == XLINK_OK);
    bind_all(&coordinator, plan->members);
    for (size_t i = 0; i < MEMBERS; ++i) {
        exchange(&coordinator, &peers[i], XLINK_FABRIC_INSTALL, false);
        CHECK(peers[i].live.closed && peers[i].live.changes == 1);
    }
    CHECK(xlink_fabric_coordinator_advance(&coordinator, clock_us()) ==
          XLINK_BUSY);
    for (size_t i = 0; i < MEMBERS; ++i) {
        exchange(&coordinator, &peers[i], XLINK_FABRIC_ACTIVATE, false);
        CHECK(!peers[i].live.closed &&
              peers[i].live.installed == plan->id.target_revision);
        direction_close(&peers[i].command);
        direction_close(&peers[i].report);
        CHECK(close(peers[i].fds[0]) == 0 && close(peers[i].fds[1]) == 0);
        CHECK(close(peers[i].journal.slot.directory_fd) == 0);
    }
    bool settled = false;
    xlink_fabric_configuration_phase_t phase;
    CHECK(xlink_fabric_coordinator_advance(&coordinator, clock_us()) ==
          XLINK_OK);
    CHECK(xlink_fabric_coordinator_state(&coordinator, &phase, &settled) ==
          XLINK_OK);
    CHECK(phase == XLINK_FABRIC_JOURNAL_COMPLETED && settled);
    CHECK(close(journal.slot.directory_fd) == 0);
    printf("protected UDP: revision=%" PRIu64
           " participants=%u single_install=2\n",
           plan->id.target_revision, (unsigned)MEMBERS);
    puts("configuration: missing reply retried, partial install gated, durable "
         "decision recovered");
}

static unsigned hex_value(char digit) {
    CHECK((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'));
    return digit <= '9' ? (unsigned)(digit - '0')
                        : (unsigned)(digit - 'a' + 10);
}

int main(int argc, char** argv) {
    if (argc != 3 || strlen(argv[2]) != 2 * XLINK_FABRIC_PLAN_DIGEST_SIZE) {
        fputs(
            "usage: xlink_fabric_control PRIVATE_DIRECTORY SYSTEM_IR_SHA256\n",
            stderr);
        return EXIT_FAILURE;
    }
    const xlink_fabric_configuration_member_t members[MEMBERS] = {
        {.participant = 2, .principal = 32},
        {.participant = 3, .principal = 33}};
    const uint32_t affected[] = {70003, 70004};
    xlink_fabric_configuration_plan_t plan = {
        .id = {.transaction = 1, .target_revision = 1, .authority = AUTHORITY},
        .members = members,
        .affected_flows = affected,
        .flow_count = 2,
        .member_count = MEMBERS};
    for (size_t i = 0; i < sizeof(plan.id.digest); ++i) {
        plan.id.digest[i] = (uint8_t)(hex_value(argv[2][2 * i]) * 16 +
                                      hex_value(argv[2][2 * i + 1]));
    }
    int root = open(argv[1], O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    CHECK(root >= 0);
    run(root, &plan);
    CHECK(close(root) == 0);
    return EXIT_SUCCESS;
}
