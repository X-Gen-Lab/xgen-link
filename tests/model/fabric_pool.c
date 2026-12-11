/**
 * \file            fabric_pool.c
 * \brief           Black-box API runner for generated Fabric pool schedules
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/fabric/pool.h>

typedef struct {
    xlink_fabric_pool_t pool;
    xlink_fabric_pool_config_t configs[2];
    xlink_fabric_pool_slot_t slot;
    xlink_fabric_pool_lease_t source;
    xlink_fabric_pool_lease_t loan;
    xlink_fabric_pool_lease_t previous;
    uint8_t data[2];
    uint64_t generation;
    bool prove;
    bool guarded;
} schedule_t;

static bool try_enter(void* context) {
    schedule_t* s = context;
    if (s->guarded) {
        return false;
    }
    s->guarded = true;
    return true;
}

static void leave(void* context) {
    ((schedule_t*)context)->guarded = false;
}

static xlink_status_t fence(void* context, uint64_t generation) {
    const schedule_t* s = context;
    if (s->guarded || generation != s->generation) {
        return XLINK_CORRUPT;
    }
    return s->prove ? XLINK_OK : XLINK_BUSY;
}

static xlink_status_t last_access(void* context,
                                  const xlink_fabric_pool_lease_t* lease,
                                  xlink_fabric_pool_mode_t mode) {
    (void)mode;
    return fence(context, lease->generation);
}

static void prepare(schedule_t* s) {
    s->configs[0] =
        (xlink_fabric_pool_config_t){.source = {1, 1, 1, 1},
                                     .target = {1, 1, 1, 2},
                                     .sync = {try_enter, leave, s},
                                     .slots = &s->slot,
                                     .payload = s->data,
                                     .payload_bytes = sizeof(s->data),
                                     .generation = 1,
                                     .last_access = last_access,
                                     .context = s,
                                     .capacity = 1,
                                     .block_size = sizeof(s->data)};
    s->configs[1] = s->configs[0];
    ++s->configs[1].generation;
    ++s->configs[1].target.boot_incarnation;
    s->generation = 1;
}

static xlink_status_t offer(schedule_t* s, xlink_fabric_pool_mode_t mode) {
    xlink_fabric_pool_lease_t old = s->loan;
    xlink_status_t result =
        xlink_fabric_pool_offer(&s->pool, &s->source, mode, 1, &s->loan);
    if (result == XLINK_OK) {
        s->previous = old;
    }
    return result;
}

static xlink_status_t step(schedule_t* s, char action) {
    uint8_t* data;
    xlink_fabric_pool_view_t view;
    xlink_status_t status;
    switch (action) {
        case 'r':
            status = xlink_fabric_pool_reserve(&s->pool, s->generation,
                                               &s->source, &data);
            if (status == XLINK_OK) {
                data[0] = 0x1A;
            }
            return status;
        case 'b':
            return offer(s, XLINK_FABRIC_BORROW);
        case 't':
            return offer(s, XLINK_FABRIC_TRANSFER);
        case 'u':
            return xlink_fabric_pool_take(&s->pool, &s->loan, &view);
        case 'x':
            return xlink_fabric_pool_take(&s->pool, &s->previous, &view);
        case 'w':
        case 'p':
            s->prove = action == 'p';
            return xlink_fabric_pool_reclaim(&s->pool, &s->loan, &s->source);
        case 'c':
            return xlink_fabric_pool_cancel(&s->pool, &s->source);
        case 'q':
            return xlink_fabric_pool_quiesce(&s->pool, s->generation);
        case 'f':
        case 'F':
            s->prove = action == 'F';
            return xlink_fabric_pool_retire(&s->pool, s->generation, fence, s);
        case 'n':
            status = xlink_fabric_pool_init(&s->pool, &s->configs[1]);
            if (status == XLINK_OK) {
                s->generation = 2;
            }
            return status;
        default:
            return XLINK_UNSUPPORTED;
    }
}

static char result_code(xlink_status_t result) {
    switch (result) {
        case XLINK_OK:
            return 'K';
        case XLINK_BUSY:
            return 'B';
        case XLINK_DENIED:
            return 'D';
        case XLINK_INVALID:
            return 'I';
        default:
            return '?';
    }
}

int main(void) {
    char actions[128];
    while (fgets(actions, sizeof(actions), stdin)) {
        size_t count = strcspn(actions, "\n");
        if (!count || !actions[count]) {
            return 1;
        }
        schedule_t schedule = {0};
        prepare(&schedule);
        if (xlink_fabric_pool_init(&schedule.pool, &schedule.configs[0]) !=
            XLINK_OK) {
            return 1;
        }
        for (size_t i = 0; i < count; ++i) {
            putchar(result_code(step(&schedule, actions[i])));
        }
        putchar('\n');
    }
    return ferror(stdin) || ferror(stdout);
}
