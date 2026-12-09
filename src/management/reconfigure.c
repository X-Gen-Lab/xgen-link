/**
 * \file            reconfigure.c
 * \brief           Authenticated local configuration gate and cutover sequence
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/management/reconfigure.h>

#include "snapshot_internal.h"

static xlink_status_t enter(xlink_reconfigure_t* change, uint64_t now) {
    if (!change) {
        return XLINK_INVALID;
    }
    if (change->calling || (change->manager && change->manager->calling)) {
        return XLINK_BUSY;
    }
    if (!change->manager || change->manager->staged_owner != change ||
        now < change->now_us || now < change->manager->now_us) {
        return XLINK_INVALID;
    }
    change->now_us = now;
    change->manager->now_us = now;
    return XLINK_OK;
}

static xlink_status_t gate(xlink_reconfigure_t* change,
                           xlink_reconfigure_gate_fn op) {
    change->calling = true;
    change->manager->calling = true;
    xlink_status_t status = op(change->ops->context, change->now_us);
    change->manager->calling = false;
    change->calling = false;
    return status;
}

static xlink_status_t finish(xlink_reconfigure_t* change,
                             xlink_reconfigure_result_t* result,
                             xlink_status_t status, bool restore, bool fault,
                             const xlink_management_snapshot_t* retired) {
    if (restore) {
        change->calling = true;
        change->manager->calling = true;
        change->ops->publish(change->ops->context, change->manager->active,
                             change->now_us);
        change->manager->calling = false;
        change->calling = false;
    }
    *result = (xlink_reconfigure_result_t){.retired = retired,
                                           .version = change->manager->version,
                                           .gate_closed = fault};
    if (fault) {
        change->phase = XLINK_RECONFIGURE_FAULTED;
        /* Fault recovery uses the original gate and drain operations only. */
        change->candidate = NULL;
        change->proof = NULL;
        change->proof_size = 0;
    } else {
        change->manager->staged_owner = NULL;
        *change = (xlink_reconfigure_t){0};
    }
    return status;
}

xlink_status_t
xlink_reconfigure_begin(xlink_reconfigure_t* change,
                        xlink_management_t* manager,
                        const xlink_reconfigure_ops_t* ops,
                        const xlink_management_snapshot_t* candidate,
                        const uint8_t* proof, size_t proof_size, uint64_t now) {
    if (!change || !manager || !ops || !ops->close || !ops->drain ||
        !ops->publish) {
        return XLINK_INVALID;
    }
    if (change->calling || change->manager || manager->staged_owner) {
        return XLINK_BUSY;
    }
    change->calling = true;
    xlink_status_t status =
        xlink_management_check(manager, candidate, proof, proof_size, now);
    change->calling = false;
    if (status != XLINK_OK) {
        return status;
    }
    *change = (xlink_reconfigure_t){.manager = manager,
                                    .ops = ops,
                                    .candidate = candidate,
                                    .proof = proof,
                                    .proof_size = proof_size,
                                    .now_us = now,
                                    .phase = XLINK_RECONFIGURE_PREPARED};
    manager->staged_owner = change;
    return XLINK_OK;
}

xlink_status_t xlink_reconfigure_step(xlink_reconfigure_t* change, uint64_t now,
                                      xlink_reconfigure_result_t* result) {
    if (!result) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(change, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (change->phase == XLINK_RECONFIGURE_FAULTED) {
        return XLINK_DENIED;
    }
    bool prepared = change->phase == XLINK_RECONFIGURE_PREPARED;
    if (prepared &&
        (change->cancelled || now >= change->candidate->expires_us)) {
        return finish(change, result,
                      change->cancelled ? XLINK_CANCELLED : XLINK_TIMEOUT,
                      false, false, NULL);
    }
    if (prepared || change->phase == XLINK_RECONFIGURE_CLOSING) {
        change->phase = XLINK_RECONFIGURE_CLOSING;
        status = gate(change, change->ops->close);
        if (status == XLINK_OK) {
            change->phase = XLINK_RECONFIGURE_DRAINING;
        }
    } else if (change->phase == XLINK_RECONFIGURE_DRAINING) {
        status = gate(change, change->ops->drain);
        if (status == XLINK_OK) {
            change->phase = XLINK_RECONFIGURE_READY;
        }
    } else {
        const xlink_management_snapshot_t* retired = NULL;
        change->calling = true;
        status = change->cancelled
                     ? XLINK_CANCELLED
                     : xlink_management_commit(
                           change->manager, change->candidate, change->proof,
                           change->proof_size, now, &retired, change);
        change->calling = false;
        if (status == XLINK_BUSY) {
            return status;
        }
        const xlink_management_snapshot_t* active = change->manager->active;
        bool safe = !change->manager->update_blocked &&
                    (!active || now < active->expires_us);
        return finish(change, result, status, safe, !safe, retired);
    }
    return status == XLINK_OK || status == XLINK_BUSY
               ? XLINK_BUSY
               : finish(change, result, status, false, true, NULL);
}

xlink_status_t xlink_reconfigure_cancel(xlink_reconfigure_t* change) {
    if (!change || !change->manager) {
        return XLINK_INVALID;
    }
    if (change->calling || change->manager->calling) {
        return XLINK_BUSY;
    }
    if (change->phase == XLINK_RECONFIGURE_FAULTED) {
        return XLINK_DENIED;
    }
    change->cancelled = true;
    return XLINK_OK;
}

xlink_status_t xlink_reconfigure_retire(xlink_reconfigure_t* change,
                                        uint64_t now) {
    xlink_status_t status = enter(change, now);
    if (status != XLINK_OK) {
        return status;
    }
    if (change->phase != XLINK_RECONFIGURE_FAULTED) {
        return XLINK_DENIED;
    }
    status = gate(change, change->ops->drain);
    if (status == XLINK_OK) {
        change->manager->staged_owner = NULL;
        *change = (xlink_reconfigure_t){0};
    }
    return status;
}
