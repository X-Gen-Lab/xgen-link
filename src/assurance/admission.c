/**
 * \file            admission.c
 * \brief           Recheck current authorization and source age before adoption
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/assurance/admission.h>

#include <string.h>

static bool overlap(const void* a, size_t a_size, const void* b,
                    size_t b_size) {
    uintptr_t first = (uintptr_t)a, second = (uintptr_t)b;
    return a_size && b_size &&
           (first <= second ? second - first < a_size
                            : first - second < b_size);
}

static void clear(xlink_assurance_t* guard) {
    volatile uint8_t* queue = guard->config->queue;
    for (uint16_t i = 0; i < guard->record.payload_size && guard->pending;
         ++i) {
        queue[i] = 0;
    }
    guard->pending = false;
}

static bool disjoint(const xlink_assurance_t* guard,
                     const xlink_assurance_config_t* config) {
    const struct {
        const void* data;
        size_t size;
    } regions[] = {{guard, sizeof(*guard)},
                   {config, sizeof(*config)},
                   {config->rx, sizeof(*config->rx)},
                   {config->management, sizeof(*config->management)},
                   {config->clock, config->clock ? sizeof(*config->clock) : 0},
                   {config->work, config->work_capacity},
                   {config->queue, config->queue_capacity}};

    for (unsigned i = 0; i < sizeof(regions) / sizeof(regions[0]); ++i) {
        uintptr_t start = (uintptr_t)regions[i].data;
        if (regions[i].size && regions[i].size - 1U > UINTPTR_MAX - start) {
            return false;
        }
        for (unsigned j = 0; j < i; ++j) {
            if (overlap(regions[i].data, regions[i].size, regions[j].data,
                        regions[j].size)) {
                return false;
            }
        }
    }
    return true;
}

xlink_status_t xlink_assurance_init(xlink_assurance_t* guard,
                                    const xlink_assurance_config_t* config) {
    if (!guard || !config || !config->rx || !config->management ||
        !config->adopt || !config->work || !config->work_capacity ||
        (config->queue_capacity && !config->queue) || !config->local_domain ||
        !config->local_epoch || !config->schema || !config->operation ||
        !config->path || config->scope > XLINK_MANAGEMENT_STATIC ||
        (config->lifetime_us && (!config->clock || !config->source_domain))) {
        return XLINK_INVALID;
    }
    if (guard->config) {
        return XLINK_BUSY;
    }
    if (!disjoint(guard, config)) {
        return XLINK_INVALID;
    }
    if (!config->rx->enabled || !config->rx->direction) {
        return XLINK_DENIED;
    }
    *guard = (xlink_assurance_t){.config = config,
                                 .direction = config->rx->direction};
    return XLINK_OK;
}

static xlink_status_t access(xlink_assurance_t* guard,
                             const xlink_assurance_observation_t* now) {
    if (!guard || !guard->config || !now) {
        return XLINK_INVALID;
    }
    if (guard->calling) {
        return XLINK_BUSY;
    }
    if (!guard->config->rx->enabled ||
        guard->config->rx->direction != guard->direction) {
        clear(guard);
        return XLINK_DENIED;
    }
    if (guard->clock_failed ||
        now->local.domain != guard->config->local_domain ||
        now->local.epoch != guard->config->local_epoch ||
        now->local.reading_us < guard->last_local_us) {
        guard->clock_failed = true;
        clear(guard);
        return XLINK_DENIED;
    }
    guard->last_local_us = now->local.reading_us;
    return XLINK_OK;
}

static xlink_status_t authorize(xlink_assurance_t* guard,
                                const xlink_canonical_record_t* record,
                                xlink_time_stamp_t source, uint64_t subject,
                                uint32_t association, uint8_t protection,
                                const xlink_assurance_observation_t* now,
                                uint64_t* version) {
    const xlink_assurance_config_t* c = guard->config;
    if (c->lifetime_us) {
        if (!source.epoch || source.domain != c->source_domain) {
            return XLINK_DENIED;
        }
        xlink_time_interval_t age;
        xlink_status_t status = xlink_time_age(c->clock, source, now->local,
                                               now->local_error_us, &age);
        if (status != XLINK_OK) {
            return status;
        }
        status = xlink_time_check_age(&age, c->lifetime_us, 0);
        if (status != XLINK_OK) {
            return status;
        }
        protection |= XLINK_MANAGEMENT_SOURCE_CLOCK;
    }
    const xlink_management_request_t query = {
        .key = {.source = {.generation = record->source_generation,
                           .domain = record->domain,
                           .node = record->source,
                           .endpoint = record->source_endpoint},
                .target = {.generation = record->target_generation,
                           .domain = record->domain,
                           .node = record->destination,
                           .endpoint = record->destination_endpoint},
                .subject = subject,
                .association = association,
                .path = c->path,
                .schema = c->schema,
                .operation = c->operation,
                .kind = record->kind},
        .credential_time = now->credential_time,
        .payload_size = record->payload_size,
        .protection = protection,
        .scope = c->scope};
    return xlink_management_authorize(c->management, &query,
                                      now->local.reading_us, version);
}

typedef struct {
    xlink_assurance_t* guard;
    const xlink_assurance_observation_t* observation;
} ingress_t;

static xlink_status_t admit(void* context,
                            const xlink_canonical_record_t* record,
                            const xlink_security_evidence_t* evidence) {
    const ingress_t* in = context;
    xlink_assurance_t* guard = in->guard;
    const xlink_assurance_config_t* c = guard->config;
    if (record->payload_size > c->queue_capacity) {
        return XLINK_NO_SPACE;
    }
    /* A neighboring key authenticates only its owner. Such policies must not
     * equate that subject with the visible source address across a relay. */
    uint8_t protection = evidence->scope == XLINK_PROTECTED_END
                             ? XLINK_MANAGEMENT_ENDPOINT
                             : XLINK_MANAGEMENT_HOP;
    xlink_time_stamp_t source = {.reading_us = evidence->stamp.reading_us,
                                 .domain = evidence->clock_domain,
                                 .epoch = evidence->stamp.epoch};
    uint64_t version;
    xlink_status_t status =
        authorize(guard, record, source, evidence->subject,
                  evidence->association, protection, in->observation, &version);
    if (status != XLINK_OK) {
        return status;
    }
    if (record->payload_size) {
        memcpy(c->queue, record->payload, record->payload_size);
    }
    guard->record = *record;
    guard->record.payload = record->payload_size ? c->queue : NULL;
    guard->source = source;
    guard->subject = evidence->subject;
    guard->association = evidence->association;
    guard->protection = protection;
    guard->pending = true;
    return XLINK_OK;
}

xlink_status_t
xlink_assurance_ingress(xlink_assurance_t* guard, const uint8_t* sealed,
                        size_t size, const xlink_assurance_observation_t* now) {
    xlink_status_t status = access(guard, now);
    if (status != XLINK_OK || guard->pending) {
        return status == XLINK_OK ? XLINK_BUSY : status;
    }
    const xlink_assurance_config_t* c = guard->config;
    if (overlap(sealed, size, c->queue, c->queue_capacity)) {
        return XLINK_INVALID;
    }
    ingress_t in = {.guard = guard, .observation = now};
    guard->calling = true;
    status = xlink_security_open(c->rx, sealed, size, c->work, c->work_capacity,
                                 admit, &in);
    guard->calling = false;
    return status;
}

xlink_status_t xlink_assurance_step(xlink_assurance_t* guard,
                                    const xlink_assurance_observation_t* now) {
    xlink_status_t status = access(guard, now);
    if (status != XLINK_OK || !guard->pending) {
        return status == XLINK_OK ? XLINK_NOT_FOUND : status;
    }
    uint64_t version;
    guard->calling = true;
    status = authorize(guard, &guard->record, guard->source, guard->subject,
                       guard->association, guard->protection, now, &version);
    if (status == XLINK_OK) {
        status =
            guard->config->adopt(guard->config->adopt_context, &guard->record,
                                 version, now->local.reading_us);
    }
    guard->calling = false;
    if (status != XLINK_BUSY) {
        clear(guard);
    }
    return status;
}

xlink_status_t xlink_assurance_close(xlink_assurance_t* guard) {
    if (!guard || !guard->config) {
        return XLINK_INVALID;
    }
    if (guard->calling) {
        return XLINK_BUSY;
    }
    clear(guard);
    *guard = (xlink_assurance_t){0};
    return XLINK_OK;
}
