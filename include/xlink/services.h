/**
 * \file            services.h
 * \brief           Bounded device management and durable update services
 * \author          X-Gen Lab
 */
#ifndef XLINK_SERVICES_H
#define XLINK_SERVICES_H

#include <xlink/config.h>
#include <xlink/types.h>
#if XLINK_HAS_PUBSUB
#include <xlink/messaging.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Standard service and event port numbers. */
typedef enum {
    XLINK_PORT_DEVICE_INFO = 0x0001,
    XLINK_PORT_ANNOUNCE = 0x0002,
    XLINK_PORT_HEARTBEAT = 0x0003,
    XLINK_PORT_ASSIGN = 0x0004,
    XLINK_PORT_DIAGNOSTICS = 0x0005,
    XLINK_PORT_CLOCK_SAMPLE = 0x0006,
    XLINK_PORT_PARAMETER_GET = 0x0010,
    XLINK_PORT_PARAMETER_SET = 0x0011,
    XLINK_PORT_LOG_RANGE = 0x0020,
    XLINK_PORT_LOG_READ = 0x0021,
    XLINK_PORT_LOG_EVENT = 0x0022,
    XLINK_PORT_FILE_SIZE = 0x0030,
    XLINK_PORT_FILE_READ = 0x0031,
    XLINK_PORT_FILE_WRITE = 0x0032,
    XLINK_PORT_ENTER_BOOT = 0x0040,
    XLINK_PORT_UPDATE_BEGIN = 0x0041,
    XLINK_PORT_UPDATE_WRITE = 0x0042,
    XLINK_PORT_UPDATE_PROGRESS = 0x0043,
    XLINK_PORT_UPDATE_FINISH = 0x0044,
    XLINK_PORT_UPDATE_ACTIVATE = 0x0045,
    XLINK_PORT_UPDATE_ABORT = 0x0046,
    XLINK_PORT_UPDATE_RESULT = 0x0047
} xlink_service_port_t;

/** \brief           Advertised independent role and capability bits. */
#define XLINK_ROLE_LEAF         0x01U
#define XLINK_ROLE_ROUTER       0x02U
#define XLINK_ROLE_GATEWAY      0x04U
#define XLINK_ROLE_MANAGER      0x08U
#define XLINK_CAP_RELIABLE      UINT32_C(0x0001)
#define XLINK_CAP_RPC           UINT32_C(0x0002)
#define XLINK_CAP_PUBSUB        UINT32_C(0x0004)
#define XLINK_CAP_STREAM        UINT32_C(0x0008)
#define XLINK_CAP_ROUTING       UINT32_C(0x0010)
#define XLINK_CAP_DISCOVERY     UINT32_C(0x0020)
#define XLINK_CAP_AEAD          UINT32_C(0x0040)
#define XLINK_CAP_OTA           UINT32_C(0x0080)
#define XLINK_CAP_FRAGMENTATION UINT32_C(0x0100)

#define XLINK_UID_SIZE       16U
#define XLINK_INFO_SIZE      36U
#define XLINK_HEARTBEAT_SIZE 6U

/** \brief           Stable physical identity and per-logical-node capabilities.
 */
typedef struct {
    uint8_t device_uid[XLINK_UID_SIZE];
    uint16_t instance_id;
    uint32_t capabilities;
    uint32_t firmware_version;
    uint16_t max_payload;
    uint8_t max_transactions;
    uint8_t roles;
    uint32_t heartbeat_ms;
    uint8_t protocol_major;
    uint8_t protocol_minor;
} xlink_device_info_t;

/** \brief           Latest product health snapshot; uptime is monotonic ms. */
typedef struct {
    uint32_t uptime_ms;
    uint32_t faults;
    uint8_t application_state;
    uint8_t health;
} xlink_health_t;

/**
 * \brief           Encode an ANNOUNCE or DEVICE_INFO response.
 * \param[in]       info: Configuration for the publishing logical node.
 * \param[out]      output: At least XLINK_INFO_SIZE bytes, written on success.
 * \param[in]       capacity: Writable bytes at output.
 * \return          Admission status for the identity and output bounds.
 */
xlink_status_t xlink_info_encode(const xlink_device_info_t* info,
                                 uint8_t* output, size_t capacity);

/**
 * \brief           Encode the compact heartbeat from the current snapshot.
 * \param[in]       health: Product-provided state.
 * \param[out]      output: At least XLINK_HEARTBEAT_SIZE bytes.
 * \param[in]       capacity: Writable bytes at output.
 * \return          OK once all fields have been serialized.
 */
xlink_status_t xlink_heartbeat_encode(const xlink_health_t* health,
                                      uint8_t* output, size_t capacity);

/** \brief           State of a registry entry at a caller-supplied instant. */
typedef enum {
    XLINK_NODE_OFFLINE,
    XLINK_NODE_RESERVED,
    XLINK_NODE_ONLINE,
    XLINK_NODE_SUSPECT
} xlink_presence_t;

/** \brief           Management data owned by one registry slot. */
typedef struct {
    xlink_device_info_t info;
    xlink_health_t health;
    uint32_t session;
    uint32_t last_seen_ms;
    uint32_t lease_ms;
    uint16_t node_id;
    bool announced;
} xlink_directory_entry_t;

/** \brief           Caller-owned registry; first..last is the allocation range.
 */
typedef struct {
    xlink_directory_entry_t* entries;
    size_t capacity;
    uint16_t first;
    uint16_t last;
} xlink_directory_t;

#if XLINK_HAS_DISCOVERY
/**
 * \brief           Bind and clear fixed registry entries in owner context.
 * \details         Borrowed entries remain exclusive until stopped. Expired
 *                  entries can be reused. Time comparisons use ms modulo 2^32.
 */
xlink_status_t xlink_directory_init(xlink_directory_t* directory,
                                    xlink_directory_entry_t* entries,
                                    size_t capacity, uint16_t first,
                                    uint16_t last);

/**
 * \brief           Reserve an available unicast address for a UID/instance.
 * \details         Returns its existing live address on duplicate admission.
 *                  Lease must be in [1, 2^31) ms. No slot changes on failure.
 */
xlink_status_t xlink_directory_assign(xlink_directory_t* directory,
                                      const uint8_t uid[XLINK_UID_SIZE],
                                      uint16_t instance_id, uint32_t now_ms,
                                      uint32_t lease_ms, uint16_t* node_id);

/**
 * \brief           Release elapsed reservations and liveness records.
 * \details         Call during periodic manager maintenance with intervals
 *                  below 2^31 ms, including quiet periods. Returns slots freed.
 */
size_t xlink_directory_expire(xlink_directory_t* directory, uint32_t now_ms);

/**
 * \brief           Return the live address entry, or NULL if it expired.
 * \details         View expires on the next directory mutation.
 */
const xlink_directory_entry_t*
xlink_directory_lookup(const xlink_directory_t* directory, uint16_t node_id,
                       uint32_t now_ms);

/** \brief           Classify one slot using the manager's monotonic clock. */
xlink_presence_t xlink_node_presence(const xlink_directory_entry_t* entry,
                                     uint32_t now_ms);

/**
 * \brief           Observe a validated announcement or heartbeat.
 * \details         The caller authorizes the sender before calling. Fresh
 *                  conflicting addresses or identities retain their old entry.
 */
xlink_status_t xlink_directory_observe(xlink_directory_t* directory,
                                       const xlink_msg_t* message,
                                       uint32_t now_ms);

#endif

#if XLINK_HAS_DISCOVERY && XLINK_HAS_PUBSUB
/**
 * \brief           Periodic publisher state for one node, initially zero.
 * \details         The product binds one messenger, one immutable identity
 *                  and an owner-serialized health snapshot. announce_ms and
 *                  the advertised heartbeat_ms must be in [1, 2^31) ms.
 */
typedef struct {
    xlink_messenger_t* messenger;
    const xlink_device_info_t* info;
    const xlink_health_t* health;
    uint16_t destination;
    const xlink_send_options_t*
        options; /**< NULL selects management priority 5. */
    uint32_t announce_ms;
    uint32_t last_announce_ms;
    uint32_t last_heartbeat_ms;
    bool announced;
    bool heartbeat_sent;
    bool last_was_announce;
} xlink_announcer_t;

/**
 * \brief           Publish at most one due announcement or heartbeat.
 * \details         Uses the node's own messaging sequence and event routing.
 *                  Writes the next relative delay in ms on success.
 * Backpressure retains the due event for the owner's next writable wakeup.
 */
xlink_status_t xlink_announcer_poll(xlink_announcer_t* publisher,
                                    uint32_t now_ms, uint32_t* delay_ms);
#endif

/** \brief           Signed 32-bit parameter backed by owner-serialized storage.
 */
typedef struct {
    uint16_t id;
    int32_t* value;
    int32_t minimum;
    int32_t maximum;
    bool writable;
} xlink_parameter_t;

/** \brief           Bounded log; all fields except supplied storage are
 * private. */
typedef struct {
    uint8_t* storage;
    size_t slots;
    size_t next_slot;
    size_t count;
    uint32_t next_sequence;
    uint8_t max_text;
} xlink_log_t;

/**
 * \brief           Bind writable ring storage in owner context.
 * \details         Each record takes 6 + max_text bytes. Oldest records are
 *                  overwritten on successful append when the ring is full.
 */
xlink_status_t xlink_log_init(xlink_log_t* log, uint8_t* storage, size_t bytes,
                              uint8_t max_text);

/**
 * \brief           Copy a record into the log before returning.
 * \param[in,out]   log: Initialized ring, serialized by its owner.
 * \param[in]       now_ms: Producer monotonic timestamp.
 * \param[in]       level: Product-defined severity.
 * \param[in]       text: Bytes, may be NULL for an empty record.
 * \param[in]       length: Text length up to the configured record capacity.
 * \return          OK on admission. An oversize record leaves the ring intact.
 */
xlink_status_t xlink_log_append(xlink_log_t* log, uint32_t now_ms,
                                uint8_t level, const uint8_t* text,
                                size_t length);

#if XLINK_HAS_PUBSUB
/**
 * \brief           Publish a retained log entry without consuming it.
 * \details         The node owner serializes the ring and messenger. The
 *                  default is best-effort priority 7. Successful admission
 *                  copies the bytes. Backpressure preserves log history.
 */
xlink_status_t xlink_log_publish(const xlink_log_t* log,
                                 xlink_messenger_t* messenger,
                                 uint16_t destination, uint32_t sequence,
                                 const xlink_send_options_t* options,
                                 uint32_t now_ms);
#endif

/** \brief           Bounded file access by product-assigned object identifier.
 */
typedef struct {
    xlink_status_t (*size)(void* context, uint16_t file, uint32_t* size);
    xlink_status_t (*read)(void* context, uint16_t file, uint32_t offset,
                           uint8_t* output, size_t size);
    xlink_status_t (*write)(void* context, uint16_t file, uint32_t offset,
                            const uint8_t* input, size_t size);
} xlink_file_ops_t;

/** \brief           Durable phases of an update identified by its operation ID.
 */
typedef enum {
    XLINK_UPDATE_EMPTY = 0,
    XLINK_UPDATE_WRITING,
    XLINK_UPDATE_VERIFIED,
    XLINK_UPDATE_SELECTED,
    XLINK_UPDATE_ABORTED
} xlink_update_phase_t;

/** \brief           Durable checkpoint. Committed counts verified writes in
 * bytes. */
typedef struct {
    uint32_t id;
    uint32_t total;
    uint32_t committed;
    uint8_t phase;
} xlink_update_state_t;

/**
 * \brief           Inactive-slot storage, authentication and boot controls.
 * \details         All operations run in service owner context. All spans are
 *                  borrowed only during the call. An OK write is durable;
 *                  repeats at a previously written offset must be safe after
 *                  power loss. save atomically replaces the full checkpoint.
 *                  verify authenticates stored bytes, target and rollback
 *                  policy. select atomically persists SELECTED together with
 *                  boot selection. enter_boot schedules transition after TX.
 *                  result reports the product's post-reboot outcome for id.
 */
typedef struct {
    xlink_status_t (*load)(void* context, xlink_update_state_t* state);
    xlink_status_t (*save)(void* context, const xlink_update_state_t* state);
    xlink_status_t (*prepare)(void* context, uint32_t id, uint32_t size);
    xlink_status_t (*write)(void* context, uint32_t offset,
                            const uint8_t* input, size_t size);
    xlink_status_t (*read)(void* context, uint32_t offset, uint8_t* output,
                           size_t size);
    xlink_status_t (*verify)(void* context, uint32_t id, uint32_t size);
    xlink_status_t (*select)(void* context, const xlink_update_state_t* state);
    xlink_status_t (*enter_boot)(void* context);
    xlink_status_t (*result)(void* context, uint32_t id, uint8_t* outcome);
} xlink_update_ops_t;

/** \brief           Product-provided inactive slot. Capacity is in image bytes.
 */
typedef struct {
    const xlink_update_ops_t* ops;
    void* context;
    uint32_t capacity;
} xlink_update_t;

/**
 * \brief           Verify the signed XLI1 trailer of a staged image.
 * \details         Optional OpenSSL provider. Input is read through bounded
 *                  synchronous calls. Checks SHA-256, Ed25519, target and
 *                  minimum firmware version. image_size includes the trailer.
 *                  OK authorizes these bytes for the configured policy.
 */
#if XLINK_HAS_OPENSSL && XLINK_HAS_OTA
xlink_status_t xlink_image_verify_ed25519(
    xlink_status_t (*read)(void* context, uint32_t offset, uint8_t* output,
                           size_t size),
    void* context, uint32_t image_size, const uint8_t public_key[32],
    uint32_t target, uint32_t minimum_version);
#endif

/** \brief           Static service bindings for a single logical node. */
typedef struct {
    const xlink_device_info_t* info;
    const xlink_health_t* health;
    const xlink_parameter_t* parameters;
    size_t parameter_count;
    xlink_directory_t* directory;
    xlink_log_t* log;
    const xlink_file_ops_t* files;
    xlink_update_t* update;
    void* context;
    uint32_t (*clock_ms)(void* context);
    uint32_t (*clock_us)(void* context);
    bool (*authorize)(void* context, const xlink_msg_t* request);
    xlink_status_t (*save_parameter)(void* context, uint16_t id, int32_t value);
} xlink_services_t;

/**
 * \brief           RPC handler for device management, files and updates.
 * \details         Install as default_service or bind individual ports.
 *                  Only DEVICE_INFO is public without an authorize callback.
 *                  Returned bytes belong to the caller, length is zero on
 *                  failure. Products serialize context and release after stop.
 */
xlink_status_t xlink_services_dispatch(void* context,
                                       const xlink_msg_t* request,
                                       uint8_t* reply, size_t capacity,
                                       size_t* length);

/**
 * \brief           Event handler suitable for the messaging on_message port.
 * \details         Requires an explicit admission policy for registry writes.
 */
xlink_status_t xlink_services_observe(void* context, const xlink_msg_t* message,
                                      uint32_t now_ms);

/**
 * \brief           Compute clock offset (remote minus local) and round trip.
 * \details         All timestamps are 32-bit microseconds, modulo 2^32.
 *                  Each interval and clock difference must span less than
 *                  2^31 us. The caller decides whether to adjust its clock.
 */
xlink_status_t xlink_clock_estimate(uint32_t t1, uint32_t t2, uint32_t t3,
                                    uint32_t t4, int32_t* offset_us,
                                    uint32_t* round_trip_us);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_SERVICES_H */
