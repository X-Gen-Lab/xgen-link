/**
 * \file            fabric_configuration.h
 * \brief           Durable Fabric configuration slot on a Linux filesystem
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_PORTS_LINUX_FABRIC_CONFIGURATION_H
#define XLINK_PORTS_LINUX_FABRIC_CONFIGURATION_H

#include <xlink/fabric/configuration.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Directory descriptor stays open through its provider's last call.
 * Give each participant and coordinator a separate private directory on a
 * durable local filesystem. The file is named xlink-configuration.journal.
 * The product excludes directory replacement, retired snapshots and storage
 * rollback. Use outside hard real-time work. Separate open descriptions and
 * an advisory lock coordinate callers that have this directory identity.
 */
typedef struct {
    int directory_fd;
    uint32_t participant;
    uint64_t authority;
} xlink_linux_configuration_journal_t;

/** \brief Explicitly provision an empty slot for a positively fresh directory.
 * Existing slots are never replaced. A missing slot during recovery is an
 * error. Product recovery must never implicitly provision an old identity.
 */
xlink_status_t xlink_linux_configuration_journal_provision(
    const xlink_linux_configuration_journal_t* journal);

/** \brief Provider callbacks. Pass an xlink_linux_configuration_journal_t
 * pointer as their context. Read resolves the currently visible record by
 * syncing the directory before returning it. Compare-and-store syncs the
 * replacement before publishing any successful result.
 */
xlink_status_t xlink_linux_configuration_journal_read(
    void* context, xlink_fabric_configuration_record_t* record);
xlink_status_t xlink_linux_configuration_journal_compare_store(
    void* context, const xlink_fabric_configuration_record_t* expected,
    const xlink_fabric_configuration_record_t* next);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_LINUX_FABRIC_CONFIGURATION_H */
