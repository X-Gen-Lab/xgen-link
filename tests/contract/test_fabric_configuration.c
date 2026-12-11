/**
 * \file            test_fabric_configuration.c
 * \brief           Exercise cross-device cutover, ordering and exact recovery
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/fabric/configuration.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

enum { OWNER = 89, FIRST = 4, SECOND = 7, P0 = 45, P1 = 67 };

static const xlink_fabric_configuration_member_t members[] = {
    {.participant = FIRST, .principal = P0},
    {.participant = SECOND, .principal = P1}};
static const uint32_t flows[] = {100, 230, 531};
static const xlink_fabric_configuration_plan_t plan = {
    .id = {.transaction = 7,
           .base_revision = 12,
           .target_revision = 13,
           .authority = OWNER,
           .digest = {0xf6, 0x16, 0xcf, 0xac, 0x97}},
    .members = members,
    .affected_flows = flows,
    .flow_count = 3,
    .member_count = 2};

typedef struct {
    xlink_fabric_configuration_record_t durable;
    xlink_status_t read_status;
    xlink_status_t write_status;
    bool persist_on_failure;
    unsigned writes;
    uint64_t* clock_us;
    uint64_t after_write_us;
} journal_t;

static xlink_status_t read_journal(void* context,
                                   xlink_fabric_configuration_record_t* r) {
    const journal_t* j = context;
    if (j->read_status == XLINK_OK) {
        *r = j->durable;
    }
    return j->read_status;
}

static xlink_status_t
write_journal(void* context,
              const xlink_fabric_configuration_record_t* expected,
              const xlink_fabric_configuration_record_t* next) {
    journal_t* j = context;
    if (expected->id.transaction != j->durable.id.transaction ||
        expected->id.authority != j->durable.id.authority ||
        expected->id.base_revision != j->durable.id.base_revision ||
        expected->id.target_revision != j->durable.id.target_revision ||
        memcmp(expected->id.digest, j->durable.id.digest,
               XLINK_FABRIC_PLAN_DIGEST_SIZE) ||
        expected->phase != j->durable.phase ||
        expected->participant != j->durable.participant ||
        next->participant != expected->participant) {
        return XLINK_CORRUPT;
    }
    if (j->write_status != XLINK_BUSY &&
        (j->write_status == XLINK_OK || j->persist_on_failure)) {
        j->durable = *next;
        ++j->writes;
        if (j->clock_us && j->after_write_us) {
            *j->clock_us = j->after_write_us;
            j->after_write_us = 0;
        }
    }
    return j->write_status;
}

typedef struct {
    journal_t journal;
    xlink_fabric_configuration_journal_t provider;
    xlink_fabric_participant_ops_t ops;
    xlink_fabric_participant_config_t config;
    xlink_fabric_participant_t state;
    uint64_t installed_revision;
    uint64_t time_us;
    uint64_t authority_until_us;
    uint8_t digest[XLINK_FABRIC_PLAN_DIGEST_SIZE];
    bool allowed;
    bool held;
    bool gate;
    bool reserved;
    unsigned reservations;
    unsigned installations;
    unsigned activations;
    unsigned restores;
} target_t;

static xlink_status_t
authorize_coordinator(void* context,
                      const xlink_fabric_configuration_plan_t* candidate,
                      uint64_t now) {
    (void)candidate;
    (void)now;
    return *(const bool*)context ? XLINK_OK : XLINK_DENIED;
}

static xlink_status_t
authorize_target(void* context,
                 const xlink_fabric_configuration_plan_t* candidate,
                 uint64_t now) {
    target_t* target = context;
    return now < target->authority_until_us
               ? authorize_coordinator(&target->allowed, candidate, now)
               : XLINK_DENIED;
}

static xlink_status_t current_time(void* context, uint64_t* now) {
    const target_t* target = context;
    *now = target->time_us;
    return XLINK_OK;
}

static xlink_status_t reserve(void* context,
                              const xlink_fabric_configuration_plan_t* p,
                              uint64_t now) {
    target_t* target = context;
    (void)p;
    (void)now;
    if (!target->reserved) {
        target->reserved = true;
        ++target->reservations;
    }
    return XLINK_OK;
}

static void close_gate(void* context,
                       const xlink_fabric_configuration_plan_t* p) {
    target_t* target = context;
    (void)p;
    target->gate = false;
}

static xlink_status_t
drain(void* context, const xlink_fabric_configuration_plan_t* p, uint64_t now) {
    target_t* target = context;
    (void)p;
    (void)now;
    if (target->gate) {
        return XLINK_CORRUPT;
    }
    return target->held ? XLINK_BUSY : XLINK_OK;
}

static xlink_status_t install(void* context,
                              const xlink_fabric_configuration_plan_t* p,
                              uint64_t now) {
    target_t* target = context;
    if (drain(context, p, now) != XLINK_OK || !target->reserved) {
        return XLINK_CORRUPT;
    }
    if (target->installed_revision != p->id.target_revision) {
        target->installed_revision = p->id.target_revision;
        ++target->installations;
    }
    memcpy(target->digest, p->id.digest, sizeof(target->digest));
    return XLINK_OK;
}

static xlink_status_t restore(void* context,
                              const xlink_fabric_configuration_plan_t* p,
                              uint64_t now) {
    target_t* target = context;
    if (drain(context, p, now) != XLINK_OK ||
        target->installed_revision != p->id.base_revision) {
        return XLINK_CORRUPT;
    }
    if (target->reserved) {
        ++target->restores;
        target->reserved = false;
    }
    return XLINK_OK;
}

static xlink_status_t verify(void* context,
                             const xlink_fabric_configuration_plan_t* p,
                             uint64_t revision, uint64_t now) {
    target_t* target = context;
    (void)now;
    if (target->installed_revision != revision ||
        (revision == p->id.target_revision &&
         memcmp(target->digest, p->id.digest, sizeof(target->digest)))) {
        return XLINK_DENIED;
    }
    return XLINK_OK;
}

static xlink_status_t open_gate(void* context,
                                const xlink_fabric_configuration_plan_t* p,
                                uint64_t revision, uint64_t now) {
    target_t* target = context;
    if (drain(context, p, now) != XLINK_OK ||
        verify(context, p, revision, now) != XLINK_OK) {
        return XLINK_CORRUPT;
    }
    target->gate = true;
    if (revision == p->id.target_revision) {
        ++target->activations;
    }
    return XLINK_OK;
}

static void setup_target(target_t* target,
                         const xlink_fabric_configuration_plan_t* candidate,
                         uint32_t participant) {
    target->journal.durable.participant = participant;
    target->journal.clock_us = &target->time_us;
    target->provider =
        (xlink_fabric_configuration_journal_t){.read = read_journal,
                                               .compare_store = write_journal,
                                               .context = &target->journal};
    target->ops =
        (xlink_fabric_participant_ops_t){.authorize = authorize_target,
                                         .current_time = current_time,
                                         .prepare = reserve,
                                         .close = close_gate,
                                         .drain = drain,
                                         .install = install,
                                         .restore = restore,
                                         .verify = verify,
                                         .open = open_gate,
                                         .context = target};
    target->config =
        (xlink_fabric_participant_config_t){.plan = candidate,
                                            .journal = &target->provider,
                                            .ops = &target->ops,
                                            .participant = participant,
                                            .generation = 11};
    target->installed_revision = candidate->id.base_revision;
    target->authority_until_us = UINT64_MAX;
    target->allowed = true;
}

static xlink_status_t init_target(target_t* target, uint64_t now) {
    target->time_us = now;
    return xlink_fabric_participant_init(&target->state, &target->config, now);
}

typedef struct {
    xlink_fabric_coordinator_t owner;
    xlink_fabric_configuration_progress_t progress[2];
    xlink_fabric_coordinator_config_t config;
    xlink_fabric_configuration_journal_t provider;
    journal_t local;
    uint64_t now;
    bool allowed;
    target_t targets[2];
} system_t;

static int setup(system_t* system) {
    system->allowed = true;
    system->provider =
        (xlink_fabric_configuration_journal_t){.read = read_journal,
                                               .compare_store = write_journal,
                                               .context = &system->local};
    system->config =
        (xlink_fabric_coordinator_config_t){.plan = &plan,
                                            .journal = &system->provider,
                                            .authorize = authorize_coordinator,
                                            .context = &system->allowed};
    CHECK(xlink_fabric_coordinator_init(&system->owner, &system->config,
                                        system->progress, 2,
                                        system->now) == XLINK_OK);
    for (unsigned i = 0; i < 2; ++i) {
        target_t* target = &system->targets[i];
        setup_target(target, &plan, members[i].participant);
        CHECK(init_target(target, system->now) == XLINK_OK);
        CHECK(target->gate);
        CHECK(xlink_fabric_coordinator_bind(
                  &system->owner, members[i].participant, members[i].principal,
                  target->config.generation, system->now) == XLINK_OK);
    }
    return 0;
}

static xlink_status_t apply(system_t* s, unsigned i,
                            const xlink_fabric_configuration_message_t* m,
                            xlink_fabric_configuration_message_t* reply) {
    target_t* target = &s->targets[i];
    target->time_us = ++s->now;
    const xlink_status_t status =
        xlink_fabric_participant_apply(&target->state, OWNER, m, s->now, reply);
    s->now = target->time_us;
    return status;
}

static xlink_status_t next(system_t* s, unsigned i,
                           xlink_fabric_configuration_message_t* m) {
    return xlink_fabric_coordinator_next(&s->owner, members[i].participant,
                                         s->now, m);
}

static int exchange(system_t* s, unsigned i, uint8_t step) {
    xlink_fabric_configuration_message_t command, report;
    CHECK(next(s, i, &command) == XLINK_OK && command.step == step);
    CHECK(apply(s, i, &command, &report) == XLINK_OK);
    CHECK(xlink_fabric_coordinator_report(&s->owner, members[i].principal,
                                          &report, s->now) == XLINK_OK);
    return 0;
}

static int prepare_and_fence(system_t* s) {
    xlink_fabric_configuration_message_t m, r = {.step = 99};
    CHECK(next(s, 0, &m) == XLINK_OK && m.step == XLINK_FABRIC_PREPARE);
    CHECK(xlink_fabric_participant_apply(&s->targets[0].state, P1, &m, s->now,
                                         &r) == XLINK_DENIED &&
          r.step == 99);
    xlink_fabric_configuration_message_t mismatch = m;
    mismatch.id.digest[0] ^= 1U;
    CHECK(apply(s, 0, &mismatch, &r) == XLINK_DENIED && r.step == 99);
    CHECK(apply(s, 0, &m, &r) == XLINK_OK);
    /* Lose the reply. Replayed PREPARE reuses the reservation and journal. */
    CHECK(apply(s, 0, &m, &r) == XLINK_OK && s->targets[0].reservations == 1 &&
          s->targets[0].journal.writes == 1);
    CHECK(xlink_fabric_coordinator_report(&s->owner, P1, &r, s->now) ==
          XLINK_DENIED);
    CHECK(xlink_fabric_coordinator_report(&s->owner, P0, &r, s->now) ==
          XLINK_OK);
    CHECK(next(s, 0, &m) == XLINK_NOT_FOUND);
    CHECK(!exchange(s, 1, XLINK_FABRIC_PREPARE));

    CHECK(next(s, 0, &m) == XLINK_OK && m.step == XLINK_FABRIC_QUIESCE);
    s->targets[0].held = true;
    r.step = 99;
    CHECK(apply(s, 0, &m, &r) == XLINK_BUSY && r.step == 99 &&
          !s->targets[0].gate && s->targets[1].gate &&
          s->targets[0].journal.durable.phase == XLINK_FABRIC_JOURNAL_PREPARED);
    CHECK(xlink_fabric_coordinator_advance(&s->owner, s->now) == XLINK_BUSY);
    s->targets[0].held = false;
    CHECK(!exchange(s, 0, XLINK_FABRIC_QUIESCE));
    CHECK(!exchange(s, 1, XLINK_FABRIC_QUIESCE));
    return 0;
}

static int commit_recovery(void) {
    system_t s = {0};
    CHECK(!setup(&s));
    CHECK(!prepare_and_fence(&s));
    xlink_fabric_configuration_message_t command, report;
    xlink_fabric_configuration_phase_t phase;
    bool settled = true;

    s.allowed = false;
    CHECK(xlink_fabric_coordinator_advance(&s.owner, s.now) == XLINK_DENIED);
    s.allowed = true;
    s.local.write_status = XLINK_BUSY;
    CHECK(xlink_fabric_coordinator_advance(&s.owner, s.now) == XLINK_BUSY &&
          s.local.durable.phase == XLINK_FABRIC_JOURNAL_PROPOSED);
    CHECK(next(&s, 0, &command) == XLINK_NOT_FOUND);
    s.local.write_status = XLINK_IO;
    s.local.persist_on_failure = true;
    CHECK(xlink_fabric_coordinator_advance(&s.owner, s.now) == XLINK_IO);
    CHECK(next(&s, 0, &command) == XLINK_BUSY &&
          xlink_fabric_coordinator_cancel(&s.owner, s.now) == XLINK_BUSY);
    CHECK(!s.targets[0].gate && !s.targets[1].gate);
    s.local.read_status = XLINK_IO;
    CHECK(xlink_fabric_coordinator_init(&s.owner, &s.config, s.progress, 2,
                                        s.now) == XLINK_IO);
    s.local.read_status = s.local.write_status = XLINK_OK;
    CHECK(xlink_fabric_coordinator_init(&s.owner, &s.config, s.progress, 2,
                                        s.now) == XLINK_OK);
    CHECK(xlink_fabric_coordinator_state(&s.owner, &phase, &settled) ==
              XLINK_OK &&
          phase == XLINK_FABRIC_JOURNAL_COMMITTED && !settled);
    CHECK(xlink_fabric_coordinator_cancel(&s.owner, s.now) == XLINK_DENIED);
    CHECK(next(&s, 0, &command) == XLINK_NOT_FOUND);
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(xlink_fabric_coordinator_bind(
                  &s.owner, members[i].participant, members[i].principal,
                  s.targets[i].config.generation, s.now) == XLINK_OK);
    }

    CHECK(next(&s, 0, &command) == XLINK_OK &&
          command.step == XLINK_FABRIC_INSTALL);
    s.targets[0].journal.write_status = XLINK_IO;
    s.targets[0].journal.persist_on_failure = true;
    CHECK(apply(&s, 0, &command, &report) == XLINK_IO && !s.targets[0].gate &&
          !s.targets[0].installations);
    CHECK(apply(&s, 0, &command, &report) == XLINK_BUSY);
    s.targets[0].journal.write_status = XLINK_OK;
    CHECK(init_target(&s.targets[0], s.now) == XLINK_OK);
    CHECK(!exchange(&s, 0, XLINK_FABRIC_INSTALL));
    CHECK(!s.targets[0].gate && s.targets[0].installations == 1);
    CHECK(next(&s, 0, &command) == XLINK_NOT_FOUND);

    /* Participant lost power. Old generation messages and reports cannot
     * advance the new binding, even though the transaction ID is unchanged. */
    CHECK(next(&s, 1, &command) == XLINK_OK &&
          command.step == XLINK_FABRIC_INSTALL);
    target_t* rebooted = &s.targets[1];
    rebooted->state = (xlink_fabric_participant_t){0};
    rebooted->gate = false;
    rebooted->reserved = false;
    ++rebooted->config.generation;
    CHECK(init_target(rebooted, s.now) == XLINK_OK && !rebooted->gate);
    CHECK(apply(&s, 1, &command, &report) == XLINK_DENIED);
    CHECK(xlink_fabric_coordinator_bind(&s.owner, SECOND, P1,
                                        rebooted->config.generation,
                                        s.now) == XLINK_OK);
    report = command;
    report.acknowledgement = true;
    CHECK(xlink_fabric_coordinator_report(&s.owner, P1, &report, s.now) ==
          XLINK_DENIED);
    CHECK(next(&s, 0, &command) == XLINK_NOT_FOUND);
    CHECK(!exchange(&s, 1, XLINK_FABRIC_INSTALL));
    CHECK(!rebooted->gate && rebooted->installations == 1);

    CHECK(next(&s, 0, &command) == XLINK_OK &&
          command.step == XLINK_FABRIC_ACTIVATE);
    s.targets[0].allowed = false;
    CHECK(apply(&s, 0, &command, &report) == XLINK_DENIED &&
          !s.targets[0].gate);
    s.targets[0].allowed = true;
    s.targets[0].journal.write_status = XLINK_IO;
    CHECK(apply(&s, 0, &command, &report) == XLINK_IO && !s.targets[0].gate);
    s.targets[0].journal.write_status = XLINK_OK;
    s.targets[0].journal.read_status = XLINK_BUSY;
    CHECK(init_target(&s.targets[0], s.now) == XLINK_BUSY);
    s.targets[0].journal.read_status = XLINK_OK;
    CHECK(init_target(&s.targets[0], s.now) == XLINK_OK);
    CHECK(!s.targets[0].gate);
    CHECK(apply(&s, 0, &command, &report) == XLINK_OK);
    CHECK(apply(&s, 0, &command, &report) == XLINK_OK && s.targets[0].gate &&
          s.targets[0].activations == 1 && s.targets[0].installations == 1);
    CHECK(xlink_fabric_coordinator_report(&s.owner, P0, &report, s.now) ==
          XLINK_OK);
    command.step = XLINK_FABRIC_CANCEL;
    CHECK(apply(&s, 0, &command, &report) == XLINK_DENIED && s.targets[0].gate);
    CHECK(!exchange(&s, 1, XLINK_FABRIC_ACTIVATE));
    CHECK(xlink_fabric_coordinator_advance(&s.owner, s.now) == XLINK_OK);
    CHECK(xlink_fabric_coordinator_state(&s.owner, &phase, &settled) ==
              XLINK_OK &&
          phase == XLINK_FABRIC_JOURNAL_COMPLETED && settled);
    CHECK(!s.targets[0].restores && !rebooted->restores && rebooted->gate);

    xlink_fabric_configuration_plan_t old = plan;
    old.id.transaction--;
    xlink_fabric_coordinator_t replacement = {0};
    s.config.plan = &old;
    CHECK(xlink_fabric_coordinator_init(&replacement, &s.config, s.progress, 2,
                                        s.now) == XLINK_DENIED);
    return 0;
}

static int abort_recovery(void) {
    system_t s = {0};
    CHECK(!setup(&s));
    CHECK(!exchange(&s, 0, XLINK_FABRIC_PREPARE));
    s.local.write_status = XLINK_IO;
    CHECK(xlink_fabric_coordinator_cancel(&s.owner, s.now) == XLINK_IO);
    CHECK(s.local.durable.phase == XLINK_FABRIC_JOURNAL_PROPOSED);
    s.local.write_status = XLINK_OK;
    CHECK(xlink_fabric_coordinator_init(&s.owner, &s.config, s.progress, 2,
                                        s.now) == XLINK_OK);
    CHECK(xlink_fabric_coordinator_cancel(&s.owner, s.now) == XLINK_OK);
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(xlink_fabric_coordinator_bind(
                  &s.owner, members[i].participant, members[i].principal,
                  s.targets[i].config.generation, s.now) == XLINK_OK);
    }
    xlink_fabric_configuration_message_t command, reply = {.step = 99};
    CHECK(next(&s, 0, &command) == XLINK_OK &&
          command.step == XLINK_FABRIC_CANCEL);
    s.targets[0].held = true;
    CHECK(apply(&s, 0, &command, &reply) == XLINK_BUSY && reply.step == 99 &&
          !s.targets[0].gate);
    s.targets[0].held = false;
    CHECK(!exchange(&s, 0, XLINK_FABRIC_CANCEL));
    CHECK(!exchange(&s, 1, XLINK_FABRIC_CANCEL));
    CHECK(s.targets[0].restores == 1 && !s.targets[0].installations &&
          s.targets[0].gate);
    CHECK(xlink_fabric_coordinator_advance(&s.owner, s.now) == XLINK_OK);

    /* A second abort from the same base persists its own terminal record.
     * Reordered requests for the previous plan or an earlier step are denied.
     */
    target_t* target = &s.targets[0];
    xlink_fabric_configuration_plan_t successor = plan;
    ++successor.id.transaction;
    ++successor.id.target_revision;
    successor.id.digest[0] ^= 1U;
    target->state = (xlink_fabric_participant_t){0};
    target->config.plan = &successor;
    CHECK(init_target(target, s.now) == XLINK_OK);
    CHECK(apply(&s, 0, &command, &reply) == XLINK_DENIED);
    command.id = successor.id;
    CHECK(apply(&s, 0, &command, &reply) == XLINK_OK && target->gate &&
          target->journal.durable.phase == XLINK_FABRIC_JOURNAL_ABORTED &&
          target->journal.durable.id.transaction == successor.id.transaction);
    command.step = XLINK_FABRIC_PREPARE;
    CHECK(apply(&s, 0, &command, &reply) == XLINK_DENIED && target->gate);
    return 0;
}

static int wire_contract(void) {
    xlink_fabric_configuration_message_t input = {.id = plan.id,
                                                  .generation = 0x04030201U,
                                                  .participant = FIRST,
                                                  .step = XLINK_FABRIC_INSTALL};
    xlink_fabric_configuration_message_t output = {0};
    uint8_t wire[XLINK_FABRIC_CONFIGURATION_MESSAGE_SIZE];
    CHECK(xlink_fabric_configuration_encode(&input, wire, sizeof(wire)) ==
          XLINK_OK);
    const uint8_t prefix[] = {
        1, 0, XLINK_FABRIC_INSTALL, 0, FIRST, 0, 0, 0, 1, 2, 3, 4, 0, 0, 0,
        0, 7};
    CHECK(!memcmp(wire, prefix, sizeof(prefix)) && wire[48] == 0xf6);
    CHECK(xlink_fabric_configuration_decode(wire, sizeof(wire), &output) ==
              XLINK_OK &&
          output.generation == input.generation && output.step == input.step &&
          !output.acknowledgement && output.id.authority == OWNER &&
          !memcmp(output.id.digest, plan.id.digest, sizeof(plan.id.digest)));
    CHECK(xlink_fabric_configuration_decode(wire, sizeof(wire) - 1, &output) ==
          XLINK_CORRUPT);
    wire[1] = 2;
    CHECK(xlink_fabric_configuration_decode(wire, sizeof(wire), &output) ==
              XLINK_CORRUPT &&
          output.step == input.step);
    return 0;
}

static int expiry_during_activation(void) {
    system_t s = {0};
    CHECK(!setup(&s));
    CHECK(!prepare_and_fence(&s));
    CHECK(xlink_fabric_coordinator_advance(&s.owner, s.now) == XLINK_OK);
    CHECK(!exchange(&s, 0, XLINK_FABRIC_INSTALL));
    CHECK(!exchange(&s, 1, XLINK_FABRIC_INSTALL));
    xlink_fabric_configuration_message_t activate, reply = {.step = 99};
    CHECK(next(&s, 0, &activate) == XLINK_OK &&
          activate.step == XLINK_FABRIC_ACTIVATE);

    target_t* target = &s.targets[0];
    target->authority_until_us = s.now + 2U;
    target->journal.after_write_us = target->authority_until_us;
    CHECK(apply(&s, 0, &activate, &reply) == XLINK_DENIED && reply.step == 99);
    CHECK(target->journal.durable.phase == XLINK_FABRIC_JOURNAL_COMPLETED &&
          target->installed_revision == plan.id.target_revision &&
          target->installations == 1 && !target->gate && !target->activations);
    CHECK(apply(&s, 0, &activate, &reply) == XLINK_DENIED && !target->gate);
    target->authority_until_us = UINT64_MAX;
    CHECK(!exchange(&s, 0, XLINK_FABRIC_ACTIVATE));
    CHECK(target->gate && target->activations == 1 &&
          target->installations == 1);
    return 0;
}

static int expiry_during_prepare_and_abort(void) {
    system_t s = {0};
    CHECK(!setup(&s));
    xlink_fabric_configuration_message_t command, reply = {.step = 99};
    CHECK(next(&s, 0, &command) == XLINK_OK &&
          command.step == XLINK_FABRIC_PREPARE);

    target_t* target = &s.targets[0];
    target->authority_until_us = s.now + 2U;
    target->journal.after_write_us = target->authority_until_us;
    CHECK(apply(&s, 0, &command, &reply) == XLINK_DENIED && reply.step == 99);
    CHECK(target->journal.durable.phase == XLINK_FABRIC_JOURNAL_PREPARED &&
          target->gate && target->reservations == 1);
    CHECK(xlink_fabric_coordinator_cancel(&s.owner, s.now) == XLINK_OK);
    CHECK(next(&s, 0, &command) == XLINK_OK &&
          command.step == XLINK_FABRIC_CANCEL);

    target->authority_until_us = s.now + 2U;
    target->journal.after_write_us = target->authority_until_us;
    CHECK(apply(&s, 0, &command, &reply) == XLINK_DENIED && reply.step == 99);
    CHECK(target->journal.durable.phase == XLINK_FABRIC_JOURNAL_ABORTED &&
          !target->gate && target->restores == 1);
    target->authority_until_us = UINT64_MAX;
    CHECK(!exchange(&s, 0, XLINK_FABRIC_CANCEL));
    CHECK(target->gate && target->restores == 1);
    return 0;
}

int main(void) {
    return wire_contract() || commit_recovery() || abort_recovery() ||
           expiry_during_activation() || expiry_during_prepare_and_abort();
}
