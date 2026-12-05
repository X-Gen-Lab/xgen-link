/**
 * \file            record_io.h
 * \brief           Linux connected UDP and nonblocking serial providers
 * \author          X-Gen Lab
 */
#ifndef XLINK_PORTS_LINUX_RECORD_IO_H
#define XLINK_PORTS_LINUX_RECORD_IO_H

#include <stddef.h>
#include <stdint.h>
#include <xlink/base/status.h>

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Prepare an already connected IPv4 or IPv6 UDP descriptor.
 * Linux rejects local IP fragmentation and datagram aggregation after this
 * call. Choose the binding cap from the concrete path MTU. The owner keeps
 * the descriptor and peer stable until it fences the binding and closes it.
 */
xlink_status_t xlink_linux_udp_prepare(int descriptor);

/** \brief One nonblocking datagram submission, compatible with
 * xlink_udp_write_fn. context points to a live int descriptor supplied by
 * the caller. OK reports kernel copy. EMSGSIZE is reported as NO_SPACE.
 */
xlink_status_t xlink_linux_udp_write(void* context, const uint8_t* data,
                                     uint16_t size);

/** \brief Read one datagram and verify its sender against the connected peer.
 * Compatible with xlink_udp_read_fn. context points to a live int descriptor.
 * Scratch bytes may change on failure. size changes only on success. A
 * truncated, empty or foreign datagram is consumed and rejected.
 */
xlink_status_t xlink_linux_udp_read(void* context, uint8_t* output,
                                    uint16_t capacity, uint16_t* size);

/** \brief Configure an owner-opened O_NONBLOCK TTY as raw 8N1, without flow
 * control. bitrate is in bits per second. The owner supplies an isolated line,
 * configured ownership and hardware drain evidence before rebinding.
 */
xlink_status_t xlink_linux_serial_prepare(int descriptor, uint32_t bitrate);

/** \brief Read one available prefix from the nonblocking serial descriptor.
 * context points to a live int descriptor. BUSY consumes no octets. An empty
 * read on the configured TTY is treated as line closure.
 */
xlink_status_t xlink_linux_serial_read(void* context, uint8_t* output,
                                       size_t capacity, size_t* size);

/** \brief Nonblocking serial COPY compatible with xlink_uart_write_fn.
 * context points to a live int descriptor, prepared for nonblocking I/O.
 * written is the accepted prefix on OK. BUSY accepts no bytes. The caller
 * serializes all reads, writes and close with its owner loop.
 */
xlink_status_t xlink_linux_serial_write(void* context, const uint8_t* data,
                                        size_t size, size_t* written);

#ifdef __cplusplus
}
#endif
#endif /* XLINK_PORTS_LINUX_RECORD_IO_H */
