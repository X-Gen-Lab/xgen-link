/**
 * \file            system.c
 * \brief           Static system activation and dependency-ordered retirement
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "system_internal.h"

static bool valid_task(const xlink_exec_task_t* task,
                       const xlink_deployment_t* deployment) {
    const unsigned allowed = XLINK_EXEC_RX | XLINK_EXEC_TX | XLINK_EXEC_DRAIN;
    return task->run && task->wcet_us &&
           task->wcet_us <= UINT32_MAX - deployment->scan_us &&
           task->service <= XLINK_EXEC_BACKGROUND &&
           !(task->flags & ~allowed) &&
           (task->period_us != 0) == (task->burst != 0) &&
           (task->service != XLINK_EXEC_BACKGROUND || task->period_us) &&
           (task->stage < deployment->stage_count ||
            (task->stage == XLINK_EXEC_UNATTACHED &&
             !(task->flags & XLINK_EXEC_DRAIN)));
}

xlink_status_t xlink_system_init(xlink_system_t* system,
                                 const xlink_deployment_t* deployment,
                                 xlink_workspace_t* workspace) {
    if (!system || !deployment || !workspace) {
        return XLINK_INVALID;
    }
    if (system->calling || system->deployment) {
        return XLINK_BUSY;
    }
    if (!deployment->generation || !deployment->now || !deployment->scan_us ||
        (deployment->stage_count && !deployment->stages) ||
        (deployment->task_count && !deployment->tasks)) {
        return XLINK_INVALID;
    }
    if (deployment->generation <= system->generation) {
        return XLINK_DENIED;
    }
    if (deployment->task_count > workspace->task_capacity ||
        (deployment->task_count && !workspace->tasks)) {
        return XLINK_NO_SPACE;
    }
    for (uint16_t i = 0; i < deployment->stage_count; ++i) {
        if (!deployment->stages[i].ops) {
            return XLINK_INVALID;
        }
    }
    for (uint16_t i = 0; i < deployment->task_count; ++i) {
        if (!valid_task(&deployment->tasks[i], deployment)) {
            return XLINK_INVALID;
        }
    }
    for (uint16_t i = 0; i < deployment->task_count; ++i) {
        workspace->tasks[i] =
            (xlink_exec_slot_t){.tokens = deployment->tasks[i].burst};
    }
    *system = (xlink_system_t){.deployment = deployment,
                               .slots = workspace->tasks,
                               .generation = deployment->generation,
                               .phase = XLINK_SYSTEM_READY};
    return XLINK_OK;
}

static xlink_system_phase_fn
retirement_operation(const xlink_system_stage_ops_t* ops, uint8_t phase) {
    switch (phase) {
        case XLINK_SYSTEM_QUIESCING:
            return ops->quiesce;
        case XLINK_SYSTEM_DRAINING:
            return ops->drain;
        case XLINK_SYSTEM_FENCING:
            return ops->fence;
        default:
            return ops->release;
    }
}

static xlink_status_t retire(xlink_system_t* system) {
    while (system->phase < XLINK_SYSTEM_STOPPED) {
        if (!system->pending_stage) {
            ++system->phase;
            system->pending_stage = system->active_stages;
            continue;
        }
        const xlink_system_stage_t* stage =
            &system->deployment->stages[system->pending_stage - 1U];
        xlink_system_phase_fn operation =
            retirement_operation(stage->ops, system->phase);
        if (operation) {
            xlink_status_t status = operation(stage->context);
            if (status != XLINK_OK) {
                return status;
            }
        }
        --system->pending_stage;
    }
    /* Preserve the activation watermark after returning caller storage. */
    *system = (xlink_system_t){.generation = system->generation,
                               .phase = XLINK_SYSTEM_STOPPED};
    return XLINK_OK;
}

static void begin_retirement(xlink_system_t* system) {
    system->phase = XLINK_SYSTEM_QUIESCING;
    system->pending_stage = system->active_stages;
}

xlink_status_t xlink_system_start(xlink_system_t* system) {
    if (!system || !system->deployment) {
        return XLINK_INVALID;
    }
    if (system->calling || system->phase != XLINK_SYSTEM_READY) {
        return XLINK_BUSY;
    }
    system->calling = true;
    system->phase = XLINK_SYSTEM_STARTING;
    xlink_status_t status = XLINK_OK;
    while (system->active_stages < system->deployment->stage_count) {
        const xlink_system_stage_t* stage =
            &system->deployment->stages[system->active_stages++];
        if (stage->ops->start) {
            status = stage->ops->start(stage->context, system->generation);
            if (status != XLINK_OK) {
                break;
            }
        }
    }
    if (status == XLINK_OK) {
        system->phase = XLINK_SYSTEM_RUNNING;
    } else {
        /* A failed stage may already own a driver or a completion ticket. */
        begin_retirement(system);
        (void)retire(system);
    }
    system->calling = false;
    return status;
}

xlink_status_t xlink_system_wake(xlink_system_t* system, uint16_t task,
                                 uint64_t generation) {
    if (!system || !generation) {
        return XLINK_INVALID;
    }
    if (system->calling) {
        return XLINK_BUSY;
    }
    if (!system->deployment || system->generation != generation) {
        return XLINK_NOT_FOUND;
    }
    if (task >= system->deployment->task_count) {
        return XLINK_INVALID;
    }
    if (!xlink_system_task_live(system, &system->deployment->tasks[task])) {
        return XLINK_DENIED;
    }
    system->slots[task].pending = true;
    return XLINK_OK;
}

xlink_status_t xlink_system_stop(xlink_system_t* system) {
    if (!system) {
        return XLINK_INVALID;
    }
    if (system->calling) {
        return XLINK_BUSY;
    }
    if (system->phase == XLINK_SYSTEM_STOPPED) {
        return XLINK_OK;
    }
    if (!system->deployment) {
        return XLINK_INVALID;
    }
    if (system->phase <= XLINK_SYSTEM_RUNNING) {
        begin_retirement(system);
    }
    system->calling = true;
    xlink_status_t status = retire(system);
    system->calling = false;
    return status;
}

xlink_system_phase_t xlink_system_state(const xlink_system_t* system) {
    if (!system) {
        return XLINK_SYSTEM_EMPTY;
    }
    if (system->phase == XLINK_SYSTEM_RUNNING && system->faulted) {
        return XLINK_SYSTEM_FAULTED;
    }
    return (xlink_system_phase_t)system->phase;
}
