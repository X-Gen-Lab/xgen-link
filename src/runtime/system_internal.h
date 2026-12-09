/**
 * \file            system_internal.h
 * \brief           Runtime task availability across lifecycle boundaries
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_RUNTIME_SYSTEM_INTERNAL_H
#define XLINK_RUNTIME_SYSTEM_INTERNAL_H

#include <xlink/runtime/system.h>

static inline bool xlink_system_task_live(const xlink_system_t* system,
                                          const xlink_exec_task_t* task) {
    if (system->phase == XLINK_SYSTEM_RUNNING) {
        return true;
    }
    if (!(task->flags & XLINK_EXEC_DRAIN)) {
        return false;
    }
    switch (system->phase) {
        case XLINK_SYSTEM_QUIESCING:
        case XLINK_SYSTEM_DRAINING:
            return task->stage < system->active_stages;
        case XLINK_SYSTEM_FENCING:
            return task->stage < system->pending_stage;
        default:
            return false;
    }
}

#endif /* XLINK_RUNTIME_SYSTEM_INTERNAL_H */
