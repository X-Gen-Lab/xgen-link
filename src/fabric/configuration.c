/**
 * \file            configuration.c
 * \brief           Durable coordination and phase-specific gate control
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/fabric/configuration.h>

#include "configuration_internal.h"

_Static_assert(XLINK_FABRIC_CONFIGURATION_MESSAGE_SIZE ==
                   16U + PLAN_ID_WIRE_SIZE,
               "configuration message geometry");

static bool valid_message(const xlink_fabric_configuration_message_t* m) {
    return m && xlink_fabric_valid_plan_id(&m->id) && m->generation &&
           m->participant && m->step >= XLINK_FABRIC_PREPARE &&
           m->step <= XLINK_FABRIC_CANCEL;
}

xlink_status_t
xlink_fabric_configuration_encode(const xlink_fabric_configuration_message_t* m,
                                  uint8_t* wire, size_t size) {
    if (!valid_message(m) || !wire ||
        size != XLINK_FABRIC_CONFIGURATION_MESSAGE_SIZE) {
        return XLINK_INVALID;
    }
    wire[0] = 1;
    wire[1] = m->acknowledgement ? 1U : 0U;
    wire[2] = m->step;
    wire[3] = 0;
    xlink_put32(wire + 4, m->participant);
    xlink_fabric_put64(wire + 8, m->generation);
    xlink_fabric_put_plan(wire + 16, &m->id);
    return XLINK_OK;
}

xlink_status_t
xlink_fabric_configuration_decode(const uint8_t* wire, size_t size,
                                  xlink_fabric_configuration_message_t* m) {
    if (!wire || !m) {
        return XLINK_INVALID;
    }
    if (size != XLINK_FABRIC_CONFIGURATION_MESSAGE_SIZE || wire[0] != 1U ||
        wire[1] > 1U || wire[3]) {
        return XLINK_CORRUPT;
    }
    xlink_fabric_configuration_message_t parsed = {
        .generation = xlink_fabric_get64(wire + 8),
        .participant = xlink_get32(wire + 4),
        .step = wire[2],
        .acknowledgement = wire[1] != 0};
    xlink_fabric_get_plan(wire + 16, &parsed.id);
    if (!valid_message(&parsed)) {
        return XLINK_CORRUPT;
    }
    *m = parsed;
    return XLINK_OK;
}

static bool valid_plan(const xlink_fabric_configuration_plan_t* plan) {
    if (!plan || !xlink_fabric_valid_plan_id(&plan->id) || !plan->members ||
        !plan->member_count || !plan->affected_flows || !plan->flow_count ||
        sizeof(*plan->affected_flows) > SIZE_MAX / plan->flow_count) {
        return false;
    }
    uint32_t previous = 0;
    for (unsigned i = 0; i < plan->member_count; ++i) {
        const xlink_fabric_configuration_member_t* m = &plan->members[i];
        if (m->participant <= previous || !m->principal) {
            return false;
        }
        previous = m->participant;
        for (unsigned j = 0; j < i; ++j) {
            if (plan->members[j].principal == m->principal) {
                return false;
            }
        }
    }
    previous = 0;
    for (uint16_t i = 0; i < plan->flow_count; ++i) {
        if (plan->affected_flows[i] <= previous) {
            return false;
        }
        previous = plan->affected_flows[i];
    }
    return true;
}

static int member(const xlink_fabric_configuration_plan_t* plan,
                  uint32_t participant) {
    for (unsigned i = 0; i < plan->member_count; ++i) {
        if (plan->members[i].participant == participant) {
            return (int)i;
        }
    }
    return -1;
}

static bool valid_journal(const xlink_fabric_configuration_journal_t* j) {
    return j && j->read && j->compare_store;
}

static xlink_status_t read_record(const xlink_fabric_configuration_journal_t* j,
                                  const xlink_fabric_configuration_plan_t* plan,
                                  uint32_t participant,
                                  xlink_fabric_configuration_record_t* record) {
    xlink_fabric_configuration_record_t loaded = {0};
    xlink_status_t status = j->read(j->context, &loaded);
    if (status != XLINK_OK) {
        return status;
    }
    if (!xlink_fabric_valid_record(&loaded) ||
        loaded.participant != participant) {
        return XLINK_CORRUPT;
    }
    if (!xlink_fabric_same_plan(&loaded.id, &plan->id) &&
        !xlink_fabric_successor(&loaded, &plan->id)) {
        return XLINK_DENIED;
    }
    *record = loaded;
    return XLINK_OK;
}

static xlink_status_t
store_record(const xlink_fabric_configuration_journal_t* j,
             xlink_fabric_configuration_record_t* record,
             const xlink_fabric_plan_id_t* id, uint8_t phase,
             bool* recovering) {
    const xlink_fabric_configuration_record_t next = {
        .id = *id, .participant = record->participant, .phase = phase};
    xlink_status_t status = j->compare_store(j->context, record, &next);
    if (status == XLINK_OK) {
        *record = next;
    } else if (status != XLINK_BUSY) {
        *recovering = true;
    }
    return status;
}

static xlink_status_t coordinator_authorize(xlink_fabric_coordinator_t* state) {
    const xlink_fabric_coordinator_config_t* c = state->config;
    state->calling = true;
    xlink_status_t status = c->authorize(c->context, c->plan, state->now_us);
    state->calling = false;
    return status;
}

static xlink_status_t coordinator_store(xlink_fabric_coordinator_t* state,
                                        uint8_t phase) {
    const xlink_fabric_coordinator_config_t* c = state->config;
    state->calling = true;
    xlink_status_t status = store_record(
        c->journal, &state->record, &c->plan->id, phase, &state->recovering);
    state->calling = false;
    return status;
}

xlink_status_t
xlink_fabric_coordinator_init(xlink_fabric_coordinator_t* state,
                              const xlink_fabric_coordinator_config_t* c,
                              xlink_fabric_configuration_progress_t* progress,
                              size_t capacity, uint64_t now) {
    if (!state || !c || !c->authorize || !valid_journal(c->journal) ||
        !valid_plan(c->plan) || !progress) {
        return XLINK_INVALID;
    }
    if (capacity < c->plan->member_count) {
        return XLINK_NO_SPACE;
    }
    if (state->calling ||
        (state->config && (!state->recovering || state->config != c ||
                           state->progress != progress))) {
        return XLINK_BUSY;
    }
    if (state->config && now < state->now_us) {
        return XLINK_INVALID;
    }
    *state = (xlink_fabric_coordinator_t){.config = c,
                                          .progress = progress,
                                          .now_us = now,
                                          .recovering = true,
                                          .calling = true};
    xlink_status_t status = read_record(c->journal, c->plan, 0, &state->record);
    state->calling = false;
    if (status == XLINK_OK &&
        !xlink_fabric_same_plan(&state->record.id, &c->plan->id)) {
        status = coordinator_authorize(state);
        if (status == XLINK_OK) {
            status = coordinator_store(state, XLINK_FABRIC_JOURNAL_PROPOSED);
        }
    }
    if (status == XLINK_OK) {
        memset(progress, 0, c->plan->member_count * sizeof(*progress));
        state->recovering = false;
    }
    return status;
}

static xlink_status_t coordinator_enter(xlink_fabric_coordinator_t* state,
                                        uint64_t now) {
    if (!state || !state->config || now < state->now_us) {
        return XLINK_INVALID;
    }
    if (state->calling || state->recovering) {
        return XLINK_BUSY;
    }
    state->now_us = now;
    return XLINK_OK;
}

xlink_status_t xlink_fabric_coordinator_bind(xlink_fabric_coordinator_t* state,
                                             uint32_t participant,
                                             uint64_t principal,
                                             uint64_t generation,
                                             uint64_t now) {
    xlink_status_t status = coordinator_enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_configuration_plan_t* plan = state->config->plan;
    int index = member(plan, participant);
    if (index < 0 || !generation ||
        principal != plan->members[index].principal) {
        return XLINK_DENIED;
    }
    xlink_fabric_configuration_progress_t* p = &state->progress[index];
    if (generation < p->generation) {
        return XLINK_DENIED;
    }
    if (generation > p->generation) {
        *p = (xlink_fabric_configuration_progress_t){.generation = generation};
    }
    return XLINK_OK;
}

static bool all(const xlink_fabric_coordinator_t* state, uint8_t step) {
    for (unsigned i = 0; i < state->config->plan->member_count; ++i) {
        uint8_t observed = state->progress[i].acknowledged;
        if (observed < step) {
            return false;
        }
    }
    return true;
}

static uint8_t command_for(const xlink_fabric_coordinator_t* state,
                           const xlink_fabric_configuration_progress_t* p) {
    if (!p->generation) {
        return 0;
    }
    switch (state->record.phase) {
        case XLINK_FABRIC_JOURNAL_PROPOSED:
            if (p->acknowledged < XLINK_FABRIC_PREPARE) {
                return XLINK_FABRIC_PREPARE;
            }
            if (p->acknowledged < XLINK_FABRIC_QUIESCE &&
                all(state, XLINK_FABRIC_PREPARE)) {
                return XLINK_FABRIC_QUIESCE;
            }
            return 0;
        case XLINK_FABRIC_JOURNAL_COMMITTED:
        case XLINK_FABRIC_JOURNAL_COMPLETED:
            if (p->acknowledged < XLINK_FABRIC_INSTALL) {
                return XLINK_FABRIC_INSTALL;
            }
            if (p->acknowledged < XLINK_FABRIC_ACTIVATE &&
                all(state, XLINK_FABRIC_INSTALL)) {
                return XLINK_FABRIC_ACTIVATE;
            }
            return 0;
        case XLINK_FABRIC_JOURNAL_ABORT:
        case XLINK_FABRIC_JOURNAL_ABORTED:
            return p->acknowledged == XLINK_FABRIC_CANCEL ? 0
                                                          : XLINK_FABRIC_CANCEL;
        default:
            return 0;
    }
}

xlink_status_t
xlink_fabric_coordinator_next(xlink_fabric_coordinator_t* state,
                              uint32_t participant, uint64_t now,
                              xlink_fabric_configuration_message_t* message) {
    if (!message) {
        return XLINK_INVALID;
    }
    xlink_status_t status = coordinator_enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_configuration_plan_t* plan = state->config->plan;
    int index = member(plan, participant);
    if (index < 0) {
        return XLINK_NOT_FOUND;
    }
    xlink_fabric_configuration_progress_t* p = &state->progress[index];
    uint8_t step = command_for(state, p);
    if (!step) {
        return XLINK_NOT_FOUND;
    }
    status = coordinator_authorize(state);
    if (status == XLINK_OK) {
        *message =
            (xlink_fabric_configuration_message_t){.id = plan->id,
                                                   .generation = p->generation,
                                                   .participant = participant,
                                                   .step = step};
        p->sent = step;
    }
    return status;
}

xlink_status_t xlink_fabric_coordinator_report(
    xlink_fabric_coordinator_t* state, uint64_t principal,
    const xlink_fabric_configuration_message_t* report, uint64_t now) {
    xlink_status_t status = coordinator_enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_configuration_plan_t* plan = state->config->plan;
    if (!valid_message(report) || !report->acknowledgement ||
        !xlink_fabric_same_plan(&report->id, &plan->id)) {
        return XLINK_DENIED;
    }
    int index = member(plan, report->participant);
    if (index < 0 || principal != plan->members[index].principal) {
        return XLINK_DENIED;
    }
    xlink_fabric_configuration_progress_t* p = &state->progress[index];
    if (report->generation != p->generation ||
        (report->step != p->sent && report->step != p->acknowledged)) {
        return XLINK_DENIED;
    }
    p->acknowledged = report->step;
    return XLINK_OK;
}

xlink_status_t
xlink_fabric_coordinator_advance(xlink_fabric_coordinator_t* state,
                                 uint64_t now) {
    xlink_status_t status = coordinator_enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    uint8_t next;
    switch (state->record.phase) {
        case XLINK_FABRIC_JOURNAL_PROPOSED:
            if (!all(state, XLINK_FABRIC_QUIESCE)) {
                return XLINK_BUSY;
            }
            next = XLINK_FABRIC_JOURNAL_COMMITTED;
            break;
        case XLINK_FABRIC_JOURNAL_COMMITTED:
            if (!all(state, XLINK_FABRIC_ACTIVATE)) {
                return XLINK_BUSY;
            }
            next = XLINK_FABRIC_JOURNAL_COMPLETED;
            break;
        case XLINK_FABRIC_JOURNAL_ABORT:
            if (!all(state, XLINK_FABRIC_CANCEL)) {
                return XLINK_BUSY;
            }
            next = XLINK_FABRIC_JOURNAL_ABORTED;
            break;
        case XLINK_FABRIC_JOURNAL_COMPLETED:
            return all(state, XLINK_FABRIC_ACTIVATE) ? XLINK_OK : XLINK_BUSY;
        case XLINK_FABRIC_JOURNAL_ABORTED:
            return all(state, XLINK_FABRIC_CANCEL) ? XLINK_OK : XLINK_BUSY;
        default:
            return XLINK_CORRUPT;
    }
    status = coordinator_authorize(state);
    return status == XLINK_OK ? coordinator_store(state, next) : status;
}

xlink_status_t
xlink_fabric_coordinator_cancel(xlink_fabric_coordinator_t* state,
                                uint64_t now) {
    xlink_status_t status = coordinator_enter(state, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (state->record.phase == XLINK_FABRIC_JOURNAL_ABORT ||
        state->record.phase == XLINK_FABRIC_JOURNAL_ABORTED) {
        return XLINK_OK;
    }
    if (state->record.phase != XLINK_FABRIC_JOURNAL_PROPOSED) {
        return XLINK_DENIED;
    }
    status = coordinator_authorize(state);
    return status == XLINK_OK
               ? coordinator_store(state, XLINK_FABRIC_JOURNAL_ABORT)
               : status;
}

xlink_status_t
xlink_fabric_coordinator_state(const xlink_fabric_coordinator_t* state,
                               xlink_fabric_configuration_phase_t* phase,
                               bool* settled) {
    if (!state || !state->config || !phase || !settled) {
        return XLINK_INVALID;
    }
    if (state->calling || state->recovering) {
        return XLINK_BUSY;
    }
    *phase = (xlink_fabric_configuration_phase_t)state->record.phase;
    *settled = (*phase == XLINK_FABRIC_JOURNAL_COMPLETED &&
                all(state, XLINK_FABRIC_ACTIVATE)) ||
               (*phase == XLINK_FABRIC_JOURNAL_ABORTED &&
                all(state, XLINK_FABRIC_CANCEL));
    return XLINK_OK;
}

static bool valid_ops(const xlink_fabric_participant_ops_t* ops) {
    return ops && ops->authorize && ops->current_time && ops->prepare &&
           ops->close && ops->drain && ops->install && ops->restore &&
           ops->verify && ops->open;
}

static void close_gate(xlink_fabric_participant_t* state) {
    const xlink_fabric_participant_config_t* c = state->config;
    c->ops->close(c->ops->context, c->plan);
    state->opened = false;
}

static xlink_status_t refresh_time(xlink_fabric_participant_t* state) {
    const xlink_fabric_participant_ops_t* ops = state->config->ops;
    uint64_t now = 0;
    xlink_status_t status = ops->current_time(ops->context, &now);
    if (status != XLINK_OK) {
        return status;
    }
    if (now < state->now_us) {
        return XLINK_INVALID;
    }
    state->now_us = now;
    return XLINK_OK;
}

static xlink_status_t verify_revision(xlink_fabric_participant_t* state,
                                      uint64_t revision) {
    const xlink_fabric_participant_config_t* c = state->config;
    xlink_status_t status = refresh_time(state);
    return status == XLINK_OK ? c->ops->verify(c->ops->context, c->plan,
                                               revision, state->now_us)
                              : status;
}

static xlink_status_t refresh_authority(xlink_fabric_participant_t* state) {
    const xlink_fabric_participant_config_t* c = state->config;
    xlink_status_t status = refresh_time(state);
    if (status == XLINK_OK) {
        status = c->ops->authorize(c->ops->context, c->plan, state->now_us);
    }
    return status;
}

static xlink_status_t open_gate(xlink_fabric_participant_t* state,
                                uint64_t revision, bool managed) {
    const xlink_fabric_participant_config_t* c = state->config;
    xlink_status_t status =
        managed ? refresh_authority(state) : refresh_time(state);
    if (status != XLINK_OK || state->opened) {
        return status;
    }
    status = c->ops->open(c->ops->context, c->plan, revision, state->now_us);
    if (status == XLINK_OK) {
        state->opened = true;
        state->fenced = false;
    } else {
        close_gate(state);
    }
    return status;
}

static xlink_status_t participant_store(xlink_fabric_participant_t* state,
                                        uint8_t phase) {
    const xlink_fabric_participant_config_t* c = state->config;
    xlink_status_t status = store_record(
        c->journal, &state->record, &c->plan->id, phase, &state->recovering);
    if (state->recovering) {
        close_gate(state);
    }
    return status;
}

xlink_status_t
xlink_fabric_participant_init(xlink_fabric_participant_t* state,
                              const xlink_fabric_participant_config_t* c,
                              uint64_t now) {
    if (!state || !c || !valid_ops(c->ops) || !valid_journal(c->journal) ||
        !valid_plan(c->plan) || !c->generation ||
        member(c->plan, c->participant) < 0) {
        return XLINK_INVALID;
    }
    if (state->calling ||
        (state->config && (!state->recovering || state->config != c))) {
        return XLINK_BUSY;
    }
    if (state->config && now < state->now_us) {
        return XLINK_INVALID;
    }
    bool verified_in_this_activation = state->confirmed_install;
    *state = (xlink_fabric_participant_t){
        .config = c, .now_us = now, .recovering = true, .calling = true};
    close_gate(state);
    xlink_status_t status =
        read_record(c->journal, c->plan, c->participant, &state->record);
    if (status == XLINK_OK &&
        !xlink_fabric_same_plan(&state->record.id, &c->plan->id)) {
        status = verify_revision(state, c->plan->id.base_revision);
        if (status == XLINK_OK) {
            status = open_gate(state, c->plan->id.base_revision, false);
        }
    }
    state->calling = false;
    state->recovering = status != XLINK_OK;
    state->confirmed_install =
        verified_in_this_activation &&
        (state->recovering ||
         ((state->record.phase == XLINK_FABRIC_JOURNAL_COMMITTED ||
           state->record.phase == XLINK_FABRIC_JOURNAL_COMPLETED) &&
          xlink_fabric_same_plan(&state->record.id, &c->plan->id)));
    return status;
}

static xlink_status_t reserve(xlink_fabric_participant_t* state) {
    if (state->prepared) {
        return XLINK_OK;
    }
    const xlink_fabric_participant_config_t* c = state->config;
    xlink_status_t status =
        c->ops->prepare(c->ops->context, c->plan, state->now_us);
    state->prepared = status == XLINK_OK;
    return status;
}

static xlink_status_t fence(xlink_fabric_participant_t* state) {
    if (state->fenced && !state->opened) {
        return XLINK_OK;
    }
    const xlink_fabric_participant_config_t* c = state->config;
    close_gate(state);
    xlink_status_t status =
        c->ops->drain(c->ops->context, c->plan, state->now_us);
    state->fenced = status == XLINK_OK;
    return status;
}

static xlink_status_t prepare(xlink_fabric_participant_t* state, bool current) {
    uint8_t phase = state->record.phase;
    if (current && phase != XLINK_FABRIC_JOURNAL_PREPARED &&
        phase != XLINK_FABRIC_JOURNAL_QUIESCED) {
        return XLINK_DENIED;
    }
    xlink_status_t status = reserve(state);
    return status == XLINK_OK && !current
               ? participant_store(state, XLINK_FABRIC_JOURNAL_PREPARED)
               : status;
}

static xlink_status_t quiesce(xlink_fabric_participant_t* state) {
    uint8_t phase = state->record.phase;
    if (phase != XLINK_FABRIC_JOURNAL_PREPARED &&
        phase != XLINK_FABRIC_JOURNAL_QUIESCED) {
        return XLINK_DENIED;
    }
    xlink_status_t status = reserve(state);
    if (status == XLINK_OK) {
        status = fence(state);
    }
    return status == XLINK_OK && phase == XLINK_FABRIC_JOURNAL_PREPARED
               ? participant_store(state, XLINK_FABRIC_JOURNAL_QUIESCED)
               : status;
}

static xlink_status_t install(xlink_fabric_participant_t* state) {
    const xlink_fabric_participant_config_t* c = state->config;
    uint8_t phase = state->record.phase;
    if (phase != XLINK_FABRIC_JOURNAL_QUIESCED &&
        phase != XLINK_FABRIC_JOURNAL_COMMITTED &&
        phase != XLINK_FABRIC_JOURNAL_COMPLETED) {
        return XLINK_DENIED;
    }
    if (!state->installed) {
        xlink_status_t status = fence(state);
        if (status == XLINK_OK) {
            status = reserve(state);
        }
        if (status == XLINK_OK && phase == XLINK_FABRIC_JOURNAL_QUIESCED) {
            status = participant_store(state, XLINK_FABRIC_JOURNAL_COMMITTED);
        }
        if (status == XLINK_OK) {
            status = c->ops->install(c->ops->context, c->plan, state->now_us);
        }
        if (status != XLINK_OK) {
            return status;
        }
    }
    xlink_status_t status = verify_revision(state, c->plan->id.target_revision);
    state->installed = status == XLINK_OK;
    if (status == XLINK_OK) {
        state->confirmed_install = true;
    } else {
        close_gate(state);
    }
    return status;
}

static xlink_status_t activate(xlink_fabric_participant_t* state) {
    uint8_t phase = state->record.phase;
    if (!state->confirmed_install ||
        (phase != XLINK_FABRIC_JOURNAL_COMMITTED &&
         phase != XLINK_FABRIC_JOURNAL_COMPLETED)) {
        return XLINK_DENIED;
    }
    uint64_t revision = state->config->plan->id.target_revision;
    xlink_status_t status =
        state->installed ? verify_revision(state, revision) : install(state);
    if (status != XLINK_OK) {
        state->installed = false;
        close_gate(state);
        return status;
    }
    if (phase != XLINK_FABRIC_JOURNAL_COMPLETED) {
        status = participant_store(state, XLINK_FABRIC_JOURNAL_COMPLETED);
    }
    return status == XLINK_OK ? open_gate(state, revision, true) : status;
}

static xlink_status_t cancel(xlink_fabric_participant_t* state, bool current) {
    uint8_t phase = state->record.phase;
    if (current && (phase == XLINK_FABRIC_JOURNAL_COMMITTED ||
                    phase == XLINK_FABRIC_JOURNAL_COMPLETED)) {
        return XLINK_DENIED;
    }
    const xlink_fabric_participant_config_t* c = state->config;
    uint64_t revision = c->plan->id.base_revision;
    if (current && phase == XLINK_FABRIC_JOURNAL_ABORTED && state->opened) {
        xlink_status_t status = verify_revision(state, revision);
        if (status != XLINK_OK) {
            close_gate(state);
        }
        return status == XLINK_OK ? refresh_authority(state) : status;
    }
    xlink_status_t status = fence(state);
    if (status == XLINK_OK &&
        (!current || (phase != XLINK_FABRIC_JOURNAL_ABORT &&
                      phase != XLINK_FABRIC_JOURNAL_ABORTED))) {
        status = participant_store(state, XLINK_FABRIC_JOURNAL_ABORT);
    }
    if (status == XLINK_OK) {
        status = c->ops->restore(c->ops->context, c->plan, state->now_us);
    }
    if (status == XLINK_OK) {
        status = verify_revision(state, revision);
    }
    if (status == XLINK_OK &&
        state->record.phase != XLINK_FABRIC_JOURNAL_ABORTED) {
        status = participant_store(state, XLINK_FABRIC_JOURNAL_ABORTED);
    }
    return status == XLINK_OK ? open_gate(state, revision, true) : status;
}

static xlink_status_t apply(xlink_fabric_participant_t* state, uint8_t step) {
    bool current =
        xlink_fabric_same_plan(&state->record.id, &state->config->plan->id);
    if (step == XLINK_FABRIC_PREPARE) {
        return prepare(state, current);
    }
    if (step == XLINK_FABRIC_CANCEL) {
        return cancel(state, current);
    }
    if (!current) {
        return XLINK_DENIED;
    }
    switch (step) {
        case XLINK_FABRIC_QUIESCE:
            return quiesce(state);
        case XLINK_FABRIC_INSTALL:
            return install(state);
        case XLINK_FABRIC_ACTIVATE:
            return activate(state);
        default:
            return XLINK_INVALID;
    }
}

xlink_status_t xlink_fabric_participant_apply(
    xlink_fabric_participant_t* state, uint64_t principal,
    const xlink_fabric_configuration_message_t* command, uint64_t now,
    xlink_fabric_configuration_message_t* report) {
    if (!state || !state->config || !report || now < state->now_us) {
        return XLINK_INVALID;
    }
    if (state->calling || state->recovering) {
        return XLINK_BUSY;
    }
    const xlink_fabric_participant_config_t* c = state->config;
    if (!valid_message(command) || command->acknowledgement ||
        principal != c->plan->id.authority ||
        command->participant != c->participant ||
        command->generation != c->generation ||
        !xlink_fabric_same_plan(&command->id, &c->plan->id)) {
        return XLINK_DENIED;
    }
    state->now_us = now;
    state->calling = true;
    xlink_status_t status = refresh_authority(state);
    if (status == XLINK_OK) {
        status = apply(state, command->step);
    }
    if (status == XLINK_OK && command->step < XLINK_FABRIC_ACTIVATE) {
        status = refresh_authority(state);
    }
    state->calling = false;
    if (status == XLINK_OK) {
        *report = *command;
        report->acknowledgement = true;
    }
    return status;
}
