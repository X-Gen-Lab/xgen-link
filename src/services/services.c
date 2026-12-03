/**
 * \file            services.c
 * \brief           Static RPC dispatch for device, parameters and diagnostics
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include "services_internal.h"

#include "../codec/bytes.h"

#include <string.h>

static int32_t signed32(uint32_t bits) {
    return bits <= INT32_MAX ? (int32_t)bits
                             : -1 - (int32_t)(UINT32_MAX - bits);
}

xlink_status_t xlink_clock_estimate(uint32_t t1, uint32_t t2, uint32_t t3,
                                    uint32_t t4, int32_t* offset_us,
                                    uint32_t* round_trip_us) {
    uint32_t elapsed = t4 - t1;
    uint32_t handling = t3 - t2;
    uint32_t arrival = t2 - t1;
    uint32_t departure = t3 - t4;
    if (offset_us == NULL || round_trip_us == NULL || elapsed > INT32_MAX ||
        handling > elapsed || arrival == (UINT32_C(1) << 31U) ||
        departure == (UINT32_C(1) << 31U)) {
        return XLINK_INVALID;
    }
    *offset_us =
        (int32_t)(((int64_t)signed32(arrival) + signed32(departure)) / 2);
    *round_trip_us = elapsed - handling;
    return XLINK_OK;
}

xlink_status_t xlink_log_init(xlink_log_t* log, uint8_t* storage, size_t bytes,
                              uint8_t max_text) {
    size_t slots = bytes / (6U + max_text);
#if SIZE_MAX > INT32_MAX
    if (slots > INT32_MAX) {
        return XLINK_INVALID;
    }
#endif
    if (log == NULL || storage == NULL || slots == 0U) {
        return XLINK_INVALID;
    }
    *log =
        (xlink_log_t){.storage = storage, .slots = slots, .max_text = max_text};
    return XLINK_OK;
}

xlink_status_t xlink_log_append(xlink_log_t* log, uint32_t now_ms,
                                uint8_t level, const uint8_t* text,
                                size_t length) {
    if (log == NULL || log->storage == NULL || log->slots == 0U ||
        (text == NULL && length != 0U)) {
        return XLINK_INVALID;
    }
    if (length > log->max_text) {
        return XLINK_NO_SPACE;
    }
    uint8_t* entry = log->storage + log->next_slot * (6U + log->max_text);
    xlink_put32(entry, now_ms);
    entry[4] = level;
    entry[5] = (uint8_t)length;
    if (length != 0U) {
        memcpy(entry + 6, text, length);
    }
    ++log->next_sequence;
    ++log->next_slot;
    if (log->next_slot == log->slots) {
        log->next_slot = 0U;
    }
    if (log->count < log->slots) {
        ++log->count;
    }
    return XLINK_OK;
}

static const uint8_t* log_entry(const xlink_log_t* log, uint32_t sequence) {
    uint32_t age = log->next_sequence - sequence;
    if (age == 0U || age > log->count) {
        return NULL;
    }
    size_t index = age <= log->next_slot
                       ? log->next_slot - (size_t)age
                       : log->slots - ((size_t)age - log->next_slot);
    return log->storage + index * (6U + log->max_text);
}

static xlink_status_t log_read(const xlink_log_t* log, uint32_t sequence,
                               uint8_t* reply, size_t capacity,
                               size_t* length) {
    const uint8_t* entry = log_entry(log, sequence);
    if (entry == NULL) {
        return XLINK_NOT_FOUND;
    }
    size_t size = 6U + entry[5];
    if (size > capacity) {
        return XLINK_NO_SPACE;
    }
    memcpy(reply, entry, size);
    *length = size;
    return XLINK_OK;
}

#if XLINK_HAS_PUBSUB
xlink_status_t xlink_log_publish(const xlink_log_t* log,
                                 xlink_messenger_t* messenger,
                                 uint16_t destination, uint32_t sequence,
                                 const xlink_send_options_t* options,
                                 uint32_t now_ms) {
    if (log == NULL || log->storage == NULL || messenger == NULL) {
        return XLINK_INVALID;
    }
    const uint8_t* entry = log_entry(log, sequence);
    if (entry == NULL) {
        return XLINK_NOT_FOUND;
    }
    xlink_send_options_t policy = XLINK_SEND_OPTIONS_INIT;
    policy.priority = 7;
    return xlink_publish(messenger, destination, XLINK_PORT_LOG_EVENT, entry,
                         6U + entry[5], options != NULL ? options : &policy,
                         now_ms, NULL);
}
#endif

static xlink_status_t parameter(const xlink_services_t* services,
                                const xlink_msg_t* msg, uint8_t* reply,
                                size_t capacity, size_t* length) {
    bool write = msg->port == XLINK_PORT_PARAMETER_SET;
    if (msg->payload_len != (write ? 6U : 2U)) {
        return XLINK_INVALID;
    }
    if (services->parameter_count != 0U && services->parameters == NULL) {
        return XLINK_INVALID;
    }
    uint16_t id = xlink_get16(msg->payload);
    for (size_t i = 0; i < services->parameter_count; ++i) {
        const xlink_parameter_t* p = &services->parameters[i];
        if (id != p->id) {
            continue;
        }
        if (p->value == NULL || p->minimum > p->maximum) {
            return XLINK_INVALID;
        }
        if (!write) {
            if (capacity < 4U) {
                return XLINK_NO_SPACE;
            }
            xlink_put32(reply, (uint32_t)*p->value);
            *length = 4U;
            return XLINK_OK;
        }
        if (!p->writable) {
            return XLINK_DENIED;
        }
        int32_t value = signed32(xlink_get32(msg->payload + 2));
        if (value < p->minimum || value > p->maximum) {
            return XLINK_INVALID;
        }
        if (services->save_parameter != NULL) {
            xlink_status_t err =
                services->save_parameter(services->context, id, value);
            if (err != XLINK_OK) {
                return err;
            }
        }
        *p->value = value;
        return XLINK_OK;
    }
    return XLINK_NOT_FOUND;
}

#if XLINK_HAS_STREAM
static xlink_status_t file(const xlink_services_t* services,
                           const xlink_msg_t* msg, uint8_t* reply,
                           size_t capacity, size_t* length) {
    if (services->files == NULL || services->files->size == NULL) {
        return XLINK_UNSUPPORTED;
    }
    bool querying = msg->port == XLINK_PORT_FILE_SIZE;
    bool reading = msg->port == XLINK_PORT_FILE_READ;
    if ((querying && msg->payload_len != 2U) ||
        (reading && msg->payload_len != 8U) ||
        (!reading && !querying && msg->payload_len <= 6U)) {
        return XLINK_INVALID;
    }
    uint16_t id = xlink_get16(msg->payload);
    uint32_t total;
    xlink_status_t err = services->files->size(services->context, id, &total);
    if (err != XLINK_OK) {
        return err;
    }
    if (querying) {
        if (capacity < 4U) {
            return XLINK_NO_SPACE;
        }
        xlink_put32(reply, total);
        *length = 4U;
        return XLINK_OK;
    }
    uint32_t offset = xlink_get32(msg->payload + 2);
    size_t bytes =
        reading ? xlink_get16(msg->payload + 6) : msg->payload_len - 6U;
    if (bytes == 0U || offset > total || bytes > total - offset) {
        return XLINK_INVALID;
    }
    if (reading) {
        if (bytes > capacity) {
            return XLINK_NO_SPACE;
        }
        if (services->files->read == NULL) {
            return XLINK_UNSUPPORTED;
        }
        err =
            services->files->read(services->context, id, offset, reply, bytes);
        if (err == XLINK_OK) {
            *length = bytes;
        }
        return err;
    }
    return services->files->write != NULL
               ? services->files->write(services->context, id, offset,
                                        msg->payload + 6, bytes)
               : XLINK_UNSUPPORTED;
}
#endif

static xlink_status_t device(const xlink_services_t* services,
                             const xlink_msg_t* msg, uint8_t* reply,
                             size_t capacity, size_t* length) {
    if (msg->payload_len != 0U) {
        return XLINK_INVALID;
    }
    if (msg->port == XLINK_PORT_DEVICE_INFO) {
        if (services->info == NULL) {
            return XLINK_UNSUPPORTED;
        }
        if (capacity < XLINK_INFO_SIZE) {
            return XLINK_NO_SPACE;
        }
        xlink_status_t err = xlink_info_encode(services->info, reply, capacity);
        if (err == XLINK_OK) {
            *length = XLINK_INFO_SIZE;
        }
        return err;
    }
    if (services->health == NULL) {
        return XLINK_UNSUPPORTED;
    }
    if (capacity < 10U) {
        return XLINK_NO_SPACE;
    }
    xlink_heartbeat_encode(services->health, reply, capacity);
    xlink_put32(reply + 6, services->health->faults);
    *length = 10U;
    return XLINK_OK;
}

xlink_status_t xlink_services_dispatch(void* context,
                                       const xlink_msg_t* request,
                                       uint8_t* reply, size_t capacity,
                                       size_t* length) {
    if (length == NULL) {
        return XLINK_INVALID;
    }
    *length = 0U;
    xlink_services_t* services = context;
    if (services == NULL || request == NULL || request->type != XLINK_REQUEST ||
        request->session == 0U || request->source == 0U ||
        request->source > XLINK_UNICAST_MAX || request->destination == 0U ||
        request->destination > XLINK_UNICAST_MAX ||
        (request->payload == NULL && request->payload_len != 0U) ||
        (reply == NULL && capacity != 0U)) {
        return XLINK_INVALID;
    }
    if (services->authorize != NULL
            ? !services->authorize(services->context, request)
            : request->port != XLINK_PORT_DEVICE_INFO) {
        return XLINK_DENIED;
    }
    switch (request->port) {
        case XLINK_PORT_DEVICE_INFO:
        case XLINK_PORT_DIAGNOSTICS:
            return device(services, request, reply, capacity, length);
        case XLINK_PORT_PARAMETER_GET:
        case XLINK_PORT_PARAMETER_SET:
            return parameter(services, request, reply, capacity, length);
        case XLINK_PORT_LOG_READ:
        case XLINK_PORT_LOG_RANGE:
            if (services->log == NULL || services->log->storage == NULL) {
                return XLINK_UNSUPPORTED;
            }
            if (request->port == XLINK_PORT_LOG_READ) {
                if (request->payload_len != 4U) {
                    return XLINK_INVALID;
                }
                return log_read(services->log, xlink_get32(request->payload),
                                reply, capacity, length);
            }
            if (request->payload_len != 0U) {
                return XLINK_INVALID;
            }
            if (capacity < 8U) {
                return XLINK_NO_SPACE;
            }
            xlink_put32(reply, services->log->next_sequence -
                                   (uint32_t)services->log->count);
            xlink_put32(reply + 4, services->log->next_sequence);
            *length = 8;
            return XLINK_OK;
        case XLINK_PORT_CLOCK_SAMPLE:
            if (request->payload_len != 4U) {
                return XLINK_INVALID;
            }
            if (capacity < 12U) {
                return XLINK_NO_SPACE;
            }
            if (services->clock_us == NULL) {
                return XLINK_UNSUPPORTED;
            }
            xlink_put32(reply + 4, services->clock_us(services->context));
            memcpy(reply, request->payload, 4U);
            xlink_put32(reply + 8, services->clock_us(services->context));
            *length = 12;
            return XLINK_OK;
        case XLINK_PORT_ASSIGN:
#if XLINK_HAS_DISCOVERY
            if (request->payload_len != 22U) {
                return XLINK_INVALID;
            }
            if (capacity < 2U) {
                return XLINK_NO_SPACE;
            }
            if (services->directory == NULL || services->clock_ms == NULL) {
                return XLINK_UNSUPPORTED;
            }
            {
                uint16_t id;
                xlink_status_t err = xlink_directory_assign(
                    services->directory, request->payload,
                    xlink_get16(request->payload + 16),
                    services->clock_ms(services->context),
                    xlink_get32(request->payload + 18), &id);
                if (err == XLINK_OK) {
                    xlink_put16(reply, id);
                    *length = 2U;
                }
                return err;
            }
#else
            return XLINK_UNSUPPORTED;
#endif
        case XLINK_PORT_FILE_SIZE:
        case XLINK_PORT_FILE_READ:
        case XLINK_PORT_FILE_WRITE:
#if XLINK_HAS_STREAM
            return file(services, request, reply, capacity, length);
#else
            return XLINK_UNSUPPORTED;
#endif
        case XLINK_PORT_ENTER_BOOT:
        case XLINK_PORT_UPDATE_BEGIN:
        case XLINK_PORT_UPDATE_WRITE:
        case XLINK_PORT_UPDATE_PROGRESS:
        case XLINK_PORT_UPDATE_FINISH:
        case XLINK_PORT_UPDATE_ACTIVATE:
        case XLINK_PORT_UPDATE_ABORT:
        case XLINK_PORT_UPDATE_RESULT:
#if XLINK_HAS_OTA
            return xlink_update_dispatch(services->update, request, reply,
                                         capacity, length);
#else
            return XLINK_UNSUPPORTED;
#endif
        default:
            return XLINK_NOT_FOUND;
    }
}

xlink_status_t xlink_services_observe(void* context, const xlink_msg_t* message,
                                      uint32_t now_ms) {
#if XLINK_HAS_DISCOVERY
    const xlink_services_t* services = context;
    if (services == NULL || message == NULL) {
        return XLINK_INVALID;
    }
    if (services->directory == NULL) {
        return XLINK_UNSUPPORTED;
    }
    if (message->port != XLINK_PORT_ANNOUNCE &&
        message->port != XLINK_PORT_HEARTBEAT) {
        return XLINK_NOT_FOUND;
    }
    if (services->authorize == NULL ||
        !services->authorize(services->context, message)) {
        return XLINK_DENIED;
    }
    return xlink_directory_observe(services->directory, message, now_ms);
#else
    (void)context;
    (void)message;
    (void)now_ms;
    return XLINK_UNSUPPORTED;
#endif
}
