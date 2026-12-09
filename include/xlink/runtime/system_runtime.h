/**
 * \file            system_runtime.h
 * \brief           Static application stages and scheduler service adapters
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_RUNTIME_SYSTEM_RUNTIME_H
#define XLINK_RUNTIME_SYSTEM_RUNTIME_H

#include <xlink/runtime/system.h>
#include <xlink/xlink.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief The application's own workspace, identity and immutable config.
 * Product node generations and the system activation generation have separate
 * issuers. Provision fresh node generations for reused bindings. The System
 * and application clocks share an owner time domain. Initialize active to
 * false.
 */
typedef struct {
    xlink_t* runtime;
    const xlink_config_t* config;
    bool active; /**< Private stage ownership. */
} xlink_system_runtime_t;

/** \brief A scheduled position in one application. Each position has its
 * own worst cost and credit declaration. Reserve payload in its component.
 */
typedef struct {
    xlink_system_runtime_t* app;
    xlink_runtime_service_t service;
    uint8_t index;
} xlink_system_runtime_job_t;

/** \brief Stage operations for an xlink_system_runtime_t context. Ports own
 * their own stage fences. Declare ports before their application users.
 */
extern const xlink_system_stage_ops_t xlink_system_runtime_stage;

/** \brief Observe only the Flow or engine selected by the static job. */
bool xlink_system_runtime_ready(void* context, uint64_t now_us,
                                xlink_exec_window_t* window);

/** \brief Advance no more than one item for the requested job. */
xlink_status_t xlink_system_runtime_run(void* context, uint64_t now_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_RUNTIME_SYSTEM_RUNTIME_H */
