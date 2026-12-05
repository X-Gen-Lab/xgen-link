/**
 * \file            udp.h
 * \brief           Complete-record datagram handoff with a bounded RX slot
 * \author          X-Gen Lab
 */
#ifndef XLINK_BINDINGS_UDP_UDP_H
#define XLINK_BINDINGS_UDP_UDP_H

#include <stdbool.h>
#include <xlink/transport/record.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Ordinary UDP payload limit portable across IPv4 and IPv6.
 * Deployment selects a smaller cap as required by the actual path MTU.
 */
#define XLINK_UDP_MAX_DATAGRAM UINT16_C(65507)

/** \brief Copy one complete datagram, or consume no send on failure. */
typedef xlink_status_t (*xlink_udp_write_fn)(void* context, const uint8_t* data,
                                             uint16_t size);

/** \brief Read exactly one datagram from the bound peer. An empty queue
 * returns BUSY without consuming a datagram. Drop a truncated datagram
 * and return NO_SPACE. On OK, size is the complete datagram length. The
 * destination may be used as scratch only until return.
 */
typedef xlink_status_t (*xlink_udp_read_fn)(void* context, uint8_t* output,
                                            uint16_t capacity, uint16_t* size);

/** \brief Choose receive, transmit or both. Receive requires read, accept,
 * residence_us and private storage of at least max_datagram bytes. Direction
 * and peer authorization are established by the deployment and its provider.
 * The binding neither segments records nor retries automatically.
 */
typedef struct {
    uint8_t* storage;
    uint16_t capacity;
    uint16_t max_datagram;
    uint32_t residence_us;
    xlink_udp_read_fn read;
    xlink_udp_write_fn write;
    void* io_context;
    xlink_record_accept_fn accept;
    void* accept_context;
} xlink_udp_config_t;

/** \brief Zero before first init. A single owner serializes all operations.
 * Members are private. Storage and configuration remain valid through deinit.
 */
typedef struct {
    const xlink_udp_config_t* config;
    uint64_t now_us;
    uint64_t first_us;
    uint64_t deadline_us;
    uint16_t size;
    bool calling;
} xlink_udp_t;

/** \brief Bind the requested direction and caller storage. */
xlink_status_t xlink_udp_init(xlink_udp_t* udp,
                              const xlink_udp_config_t* config);

/** \brief Offer exactly one complete record to the datagram provider.
 * Compatible with xlink_record_submit_fn. The provider copies before
 * returning OK. On BUSY the caller can retry the same record and deadline.
 */
xlink_status_t xlink_udp_submit(void* context, const xlink_record_t* record,
                                uint64_t now_us);

/** \brief Advance one receive offer. A complete datagram stays in its slot
 * across BUSY, with its original first and deadline values. Retry the slot
 * before dequeuing another datagram. The receive anchor is this owner's read
 * attempt; queue time before that anchor belongs to deployment evidence.
 */
xlink_status_t xlink_udp_rx_step(xlink_udp_t* udp, uint64_t now_us);

/** \brief Discard a staged copy and release the binding after provider fence.
 * Reentry during a callback returns BUSY without releasing the binding.
 */
xlink_status_t xlink_udp_deinit(xlink_udp_t* udp);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_BINDINGS_UDP_UDP_H */
