/**
 * \file            system_runtime.c
 * \brief           Place application work and retirement under the owner
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/runtime/system_runtime.h>

static xlink_status_t start(void* context, uint64_t generation) {
    (void)generation;
    xlink_system_runtime_t* app = context;
    if (!app || !app->runtime || !app->config) {
        return XLINK_INVALID;
    }
    if (app->active) {
        return XLINK_BUSY;
    }
    const xlink_status_t result = xlink_init(app->runtime, app->config);
    app->active = result == XLINK_OK;
    return result;
}

static xlink_status_t quiesce(void* context) {
    xlink_system_runtime_t* app = context;
    return app && app->active ? xlink_runtime_quiesce(app->runtime) : XLINK_OK;
}

static xlink_status_t drain(void* context) {
    xlink_system_runtime_t* app = context;
    return app && app->active ? xlink_runtime_drain(app->runtime) : XLINK_OK;
}

static xlink_status_t release(void* context) {
    xlink_system_runtime_t* app = context;
    if (!app || !app->active) {
        return XLINK_OK;
    }
    const xlink_status_t status = xlink_deinit(app->runtime);
    if (status == XLINK_OK) {
        app->active = false;
    }
    return status;
}

const xlink_system_stage_ops_t xlink_system_runtime_stage = {
    .start = start,
    .quiesce = quiesce,
    .drain = drain,
    .release = release,
};

bool xlink_system_runtime_ready(void* context, uint64_t now,
                                xlink_exec_window_t* window) {
    const xlink_system_runtime_job_t* job = context;
    return job && job->app && job->app->active && window &&
           xlink_runtime_service_next(job->app->runtime, job->service,
                                      job->index, now, &window->ready_us,
                                      &window->deadline_us);
}

xlink_status_t xlink_system_runtime_run(void* context, uint64_t now) {
    (void)now;
    const xlink_system_runtime_job_t* job = context;
    return job && job->app && job->app->active
               ? xlink_runtime_service_step(job->app->runtime, job->service,
                                            job->index)
               : XLINK_INVALID;
}
