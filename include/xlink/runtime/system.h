/**
 * \file            system.h
 * \brief           Single-owner deployment, scheduling and retirement
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#ifndef XLINK_RUNTIME_SYSTEM_H
#define XLINK_RUNTIME_SYSTEM_H

#include <stdbool.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Owner-clock reader in monotonic microseconds. */
typedef uint64_t (*xlink_system_clock_fn)(void* context);

/** \brief Work selection order, with independent lower-class accounting. */
typedef enum {
    XLINK_EXEC_CRITICAL = 0,
    XLINK_EXEC_REALTIME,
    XLINK_EXEC_TRANSACTIONAL,
    XLINK_EXEC_BACKGROUND
} xlink_exec_service_t;

/** \brief Worst-case record charges and permission for terminal work. */
typedef enum {
    XLINK_EXEC_RX = 1U << 0,
    XLINK_EXEC_TX = 1U << 1,
    XLINK_EXEC_DRAIN = 1U << 2
} xlink_exec_task_flags_t;

/** \brief A task without a lifecycle stage, eligible during normal service. */
#define XLINK_EXEC_UNATTACHED UINT16_MAX

/** \brief Earliest eligibility and absolute ordering key on the owner clock.
 * Use UINT64_MAX for no deadline. Only a ready Realtime task compares the
 * deadline. The component separately checks expiry at the point of use.
 */
typedef struct {
    uint64_t ready_us;
    uint64_t deadline_us;
} xlink_exec_window_t;

/** \brief Bounded readiness observation. Populate window only when known. */
typedef bool (*xlink_exec_ready_fn)(void* context, uint64_t now_us,
                                    xlink_exec_window_t* window);

/** \brief Attempt one bounded item using the owner's dispatch time. BUSY or
 * NOT_FOUND spends this attempt. An exhausted provider removes readiness
 * until its next external event. A component owns queued data, final-use
 * checks, effect, retries and release.
 */
typedef xlink_status_t (*xlink_exec_run_fn)(void* context, uint64_t now_us);

/** \brief Statically reserved scheduler lane. Every selected action pays
 * wcet_us plus the scan bound. RX and TX each charge at most one record.
 * A periodic token refills every period_us up to burst, with no saved time
 * while full. Both are zero for an externally shaped lane. A Background
 * lane supplies a positive period and burst. A DRAIN lane names its owner
 * stage and only advances accepted or terminal work during retirement.
 * Critical uses table order. Realtime uses earliest deadline, then table
 * order. Transactional and Background use independent round robin cursors.
 */
typedef struct {
    xlink_exec_ready_fn ready;
    xlink_exec_run_fn run;
    void* context;
    uint32_t wcet_us;
    uint32_t period_us;
    uint16_t burst;
    uint16_t stage;
    uint8_t service;
    uint8_t flags;
} xlink_exec_task_t;

/** \brief Independent per-poll limits. A zero limit gives zero credit in
 * that dimension. An observation scan needs scan_us and permits zero work.
 */
typedef struct {
    uint32_t max_work_items;
    uint32_t max_cpu_us;
    uint16_t max_rx_records;
    uint16_t max_tx_records;
} xlink_exec_budget_t;

/** \brief Limits on scan and dispatch. A timed poll requires an assumed upper
 * bound on both clock overhead and callback work.
 */
typedef enum {
    XLINK_EXEC_LIMIT_WORK = 1U << 0,
    XLINK_EXEC_LIMIT_CPU = 1U << 1,
    XLINK_EXEC_LIMIT_RX = 1U << 2,
    XLINK_EXEC_LIMIT_TX = 1U << 3,
    XLINK_EXEC_LIMIT_RESERVE = 1U << 4,
    XLINK_EXEC_OVERRUN = 1U << 5
} xlink_exec_limit_flags_t;

/** \brief Counts submitted to the budget, elapsed CPU-clock observation,
 * and the earliest owner wake. Counts include refused provider attempts.
 * charged_us includes modeled scan and work cost. cpu_us is measured by
 * the supplied clock. When no timer is known, await explicit readiness.
 * error_task is a task index or XLINK_EXEC_UNATTACHED.
 */
typedef struct {
    uint64_t cpu_us;
    uint64_t next_us;
    uint32_t work_items;
    uint32_t charged_us;
    uint16_t rx_records;
    uint16_t tx_records;
    uint16_t error_task;
    uint8_t limits;
    bool has_next;
} xlink_exec_result_t;

/** \brief One bounded activation attempt. The provider retains any early
 * events until owner service begins. Every attempted stage can be quiesced
 * and released, including after a partial start failure.
 */
typedef xlink_status_t (*xlink_system_start_fn)(void* context,
                                                uint64_t generation);

/** \brief A lifecycle operation on the owner. BUSY retains stage state and
 * requests retry. Every other failure retains the same retirement cursor.
 */
typedef xlink_status_t (*xlink_system_phase_fn)(void* context);

/** \brief Stage boundaries in owner order. Each boundary is completed once.
 * Quiesce closes new admission and keeps accepted progress routes open.
 * Drain settles or cancels accepted work. Fence proves device, IRQ and DMA
 * last access and stops event delivery to this activation. Release returns
 * memory only after all stages have been fenced. A null operation has no
 * obligation at that boundary. Partial activation remains safe to retire.
 */
typedef struct {
    xlink_system_start_fn start;
    xlink_system_phase_fn quiesce;
    xlink_system_phase_fn drain;
    xlink_system_phase_fn fence;
    xlink_system_phase_fn release;
} xlink_system_stage_ops_t;

/** \brief Deployment entry in dependency order, with dependencies first. */
typedef struct {
    const xlink_system_stage_ops_t* ops;
    void* context;
} xlink_system_stage_t;

/** \brief Immutable deployment borrowed through retirement. generation is a
 * trusted, strictly advancing owner activation identity. now is the release
 * and deadline clock. cpu_now accounts for owner execution or falls back to
 * the elapsed wall bound. scan_us bounds one complete selection pass,
 * including readiness observations, clock calls and dispatch accounting.
 * reserve protects credits for Critical and Realtime within one poll. The
 * deployer separately reserves backing payload, queues and driver capacity.
 */
typedef struct {
    const xlink_system_stage_t* stages;
    const xlink_exec_task_t* tasks;
    xlink_system_clock_fn now;
    void* clock_context;
    xlink_system_clock_fn cpu_now;
    void* cpu_context;
    uint64_t generation;
    uint32_t scan_us;
    xlink_exec_budget_t reserve;
    uint16_t stage_count;
    uint16_t task_count;
} xlink_deployment_t;

/** \brief One private owner slot per deployment task. */
typedef struct {
    uint64_t refill_us;
    uint16_t tokens;
    bool pending;
} xlink_exec_slot_t;

/** \brief Exclusive workspace storage stays live until stop succeeds.
 * Task slots are disjoint from the owner, borrowed tables and provider state.
 * The workspace descriptor itself is borrowed only during init.
 */
typedef struct {
    xlink_exec_slot_t* tasks;
    uint16_t task_capacity;
} xlink_workspace_t;

/** \brief Observable activation and retirement boundary. */
typedef enum {
    XLINK_SYSTEM_EMPTY = 0,
    XLINK_SYSTEM_READY,
    XLINK_SYSTEM_STARTING,
    XLINK_SYSTEM_RUNNING,
    XLINK_SYSTEM_QUIESCING,
    XLINK_SYSTEM_DRAINING,
    XLINK_SYSTEM_FENCING,
    XLINK_SYSTEM_RELEASING,
    XLINK_SYSTEM_STOPPED,
    XLINK_SYSTEM_FAULTED
} xlink_system_phase_t;

/** \brief Caller-owned single-executor state. Zero before first use. Keep
 * the generation watermark across activations. Fields are private.
 */
typedef struct {
    const xlink_deployment_t* deployment;
    xlink_exec_slot_t* slots;
    uint64_t generation;
    uint64_t last_now;
    uint64_t last_cpu;
    uint16_t active_stages;
    uint16_t pending_stage;
    uint16_t transaction_cursor;
    uint16_t background_cursor;
    uint8_t phase;
    bool calling;
    bool faulted;
} xlink_system_t;

/** \brief Validate immutable tables and reserve caller storage. Refusal
 * changes neither live deployment nor candidate workspace.
 */
xlink_status_t xlink_system_init(xlink_system_t* system,
                                 const xlink_deployment_t* deployment,
                                 xlink_workspace_t* workspace);

/** \brief Activate stages in dependency order. A failure starts reverse
 * retirement of every attempted stage. Call stop until retired if needed.
 */
xlink_status_t xlink_system_start(xlink_system_t* system);

/** \brief Run eligible tasks within modeled credit and observe real elapsed
 * microseconds. No new item starts unless its declared cost fits. The call
 * cannot preempt a running callback. An observed overrun or regressed clock
 * stops normal polls, while terminal service and explicit stop remain open.
 */
xlink_status_t xlink_system_poll(xlink_system_t* system,
                                 const xlink_exec_budget_t* budget,
                                 xlink_exec_result_t* result);

/** \brief Coalesce a readiness event on the owner. The provider retains all
 * events and reports further readiness if multiple items are queued. Call
 * after transferring events from the ISR or OS context. An old generation
 * cannot mark work ready. The return conveys acceptance of the wake only.
 */
xlink_status_t xlink_system_wake(xlink_system_t* system, uint16_t task,
                                 uint64_t generation);

/** \brief Advance retirement in reverse stage order at each boundary.
 * BUSY keeps storage borrowed and allows eligible terminal owner work.
 * OK ends all borrows. Continue to keep the generation watermark.
 */
xlink_status_t xlink_system_stop(xlink_system_t* system);

/** \brief Read the current phase from the owner context. A live activation
 * with an execution or clock fault reports FAULTED until retirement starts.
 */
xlink_system_phase_t xlink_system_state(const xlink_system_t* system);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_RUNTIME_SYSTEM_H */
