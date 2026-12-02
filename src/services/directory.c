/**
 * \file            directory.c
 * \brief           Capability records and bounded unicast address leasing
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/services.h>

#include "../codec/bytes.h"

#include <string.h>

static bool uid_valid(const uint8_t* uid) {
    if (uid != NULL) {
        for (size_t i = 0; i < XLINK_UID_SIZE; ++i) {
            if (uid[i] != 0U) {
                return true;
            }
        }
    }
    return false;
}

static bool valid_info(const xlink_device_info_t* info) {
    return info != NULL && uid_valid(info->device_uid) &&
           info->max_payload != 0U && info->protocol_major == 1U &&
           info->heartbeat_ms <= INT32_MAX / 3U;
}

xlink_status_t xlink_info_encode(const xlink_device_info_t* info, uint8_t* out,
                                 size_t capacity) {
    if (out == NULL || !valid_info(info)) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_INFO_SIZE) {
        return XLINK_NO_SPACE;
    }
    memcpy(out, info->device_uid, XLINK_UID_SIZE);
    xlink_put16(out + 16, info->instance_id);
    xlink_put32(out + 18, info->capabilities);
    xlink_put32(out + 22, info->firmware_version);
    xlink_put16(out + 26, info->max_payload);
    out[28] = info->max_transactions;
    out[29] = info->roles;
    xlink_put32(out + 30, info->heartbeat_ms);
    out[34] = info->protocol_major;
    out[35] = info->protocol_minor;
    return XLINK_OK;
}

xlink_status_t xlink_heartbeat_encode(const xlink_health_t* health,
                                      uint8_t* out, size_t capacity) {
    if (health == NULL || out == NULL) {
        return XLINK_INVALID;
    }
    if (capacity < XLINK_HEARTBEAT_SIZE) {
        return XLINK_NO_SPACE;
    }
    xlink_put32(out, health->uptime_ms);
    out[4] = health->application_state;
    out[5] = health->health;
    return XLINK_OK;
}

#if XLINK_HAS_DISCOVERY
static xlink_device_info_t decode_info(const uint8_t* data) {
    xlink_device_info_t info;
    memcpy(info.device_uid, data, XLINK_UID_SIZE);
    info.instance_id = xlink_get16(data + 16);
    info.capabilities = xlink_get32(data + 18);
    info.firmware_version = xlink_get32(data + 22);
    info.max_payload = xlink_get16(data + 26);
    info.max_transactions = data[28];
    info.roles = data[29];
    info.heartbeat_ms = xlink_get32(data + 30);
    info.protocol_major = data[34];
    info.protocol_minor = data[35];
    return info;
}

static bool same_identity(const xlink_directory_entry_t* entry,
                          const uint8_t* uid, uint16_t instance_id) {
    return entry->info.instance_id == instance_id &&
           memcmp(entry->info.device_uid, uid, XLINK_UID_SIZE) == 0;
}

xlink_status_t xlink_directory_init(xlink_directory_t* directory,
                                    xlink_directory_entry_t* entries,
                                    size_t capacity, uint16_t first,
                                    uint16_t last) {
    if (directory == NULL || capacity == 0U || entries == NULL ||
        capacity > SIZE_MAX / sizeof(*entries) || first == 0U || last < first ||
        last > XLINK_UNICAST_MAX) {
        return XLINK_INVALID;
    }
    memset(entries, 0, capacity * sizeof(*entries));
    *directory = (xlink_directory_t){entries, capacity, first, last};
    return XLINK_OK;
}

xlink_presence_t xlink_node_presence(const xlink_directory_entry_t* entry,
                                     uint32_t now_ms) {
    if (entry == NULL || entry->node_id == 0U ||
        now_ms - entry->last_seen_ms >= entry->lease_ms) {
        return XLINK_NODE_OFFLINE;
    }
    if (!entry->announced) {
        return XLINK_NODE_RESERVED;
    }
    uint32_t period = entry->info.heartbeat_ms;
    return now_ms - entry->last_seen_ms >= period + (period + 1U) / 2U
               ? XLINK_NODE_SUSPECT
               : XLINK_NODE_ONLINE;
}

static xlink_directory_entry_t* find_address(const xlink_directory_t* registry,
                                             uint16_t id, uint32_t now_ms) {
    for (size_t i = 0; i < registry->capacity; ++i) {
        xlink_directory_entry_t* e = &registry->entries[i];
        if (e->node_id == id &&
            xlink_node_presence(e, now_ms) != XLINK_NODE_OFFLINE) {
            return e;
        }
    }
    return NULL;
}

const xlink_directory_entry_t*
xlink_directory_lookup(const xlink_directory_t* directory, uint16_t node_id,
                       uint32_t now_ms) {
    return directory != NULL && directory->entries != NULL
               ? find_address(directory, node_id, now_ms)
               : NULL;
}

size_t xlink_directory_expire(xlink_directory_t* directory, uint32_t now_ms) {
    size_t expired = 0U;
    if (directory != NULL && directory->entries != NULL) {
        for (size_t i = 0; i < directory->capacity; ++i) {
            xlink_directory_entry_t* entry = &directory->entries[i];
            if (entry->node_id != 0U &&
                xlink_node_presence(entry, now_ms) == XLINK_NODE_OFFLINE) {
                entry->node_id = 0U;
                ++expired;
            }
        }
    }
    return expired;
}

xlink_status_t xlink_directory_assign(xlink_directory_t* directory,
                                      const uint8_t uid[XLINK_UID_SIZE],
                                      uint16_t instance_id, uint32_t now_ms,
                                      uint32_t lease_ms, uint16_t* node_id) {
    if (directory == NULL || directory->entries == NULL || node_id == NULL ||
        !uid_valid(uid) || lease_ms == 0U || lease_ms > INT32_MAX) {
        return XLINK_INVALID;
    }
    xlink_directory_entry_t* available = NULL;
    for (size_t i = 0; i < directory->capacity; ++i) {
        xlink_directory_entry_t* entry = &directory->entries[i];
        if (xlink_node_presence(entry, now_ms) == XLINK_NODE_OFFLINE) {
            if (available == NULL) {
                available = entry;
            }
        } else if (same_identity(entry, uid, instance_id)) {
            *node_id = entry->node_id;
            return XLINK_OK;
        }
    }
    if (available != NULL) {
        for (uint16_t candidate = directory->first;
             candidate <= directory->last; ++candidate) {
            if (find_address(directory, candidate, now_ms) != NULL) {
                continue;
            }
            *available = (xlink_directory_entry_t){.node_id = candidate,
                                                   .last_seen_ms = now_ms,
                                                   .lease_ms = lease_ms};
            memcpy(available->info.device_uid, uid, XLINK_UID_SIZE);
            available->info.instance_id = instance_id;
            *node_id = candidate;
            return XLINK_OK;
        }
    }
    return XLINK_NO_SPACE;
}

static xlink_status_t announce(xlink_directory_t* directory,
                               const xlink_msg_t* message, uint32_t now_ms) {
    if (message->payload_len != XLINK_INFO_SIZE) {
        return XLINK_INVALID;
    }
    xlink_device_info_t info = decode_info(message->payload);
    if (!valid_info(&info) || info.heartbeat_ms == 0U) {
        return XLINK_INVALID;
    }
    xlink_directory_entry_t* slot = NULL;
    for (size_t i = 0; i < directory->capacity; ++i) {
        xlink_directory_entry_t* entry = &directory->entries[i];
        if (xlink_node_presence(entry, now_ms) == XLINK_NODE_OFFLINE) {
            if (slot == NULL) {
                slot = entry;
            }
            continue;
        }
        bool same = same_identity(entry, info.device_uid, info.instance_id);
        if (entry->node_id == message->source) {
            /* A delayed announcement cannot resurrect an old incarnation. */
            if (!same ||
                (entry->announced && entry->session != message->session)) {
                return XLINK_DUPLICATE;
            }
            slot = entry;
            break;
        }
        if (same) {
            return XLINK_DUPLICATE;
        }
    }
    if (slot == NULL) {
        return XLINK_NO_SPACE;
    }
    if (xlink_node_presence(slot, now_ms) == XLINK_NODE_OFFLINE) {
        slot->health = (xlink_health_t){0};
    }
    slot->info = info;
    slot->session = message->session;
    slot->node_id = message->source;
    slot->announced = true;
    slot->lease_ms = info.heartbeat_ms * 3U;
    slot->last_seen_ms = now_ms;
    return XLINK_OK;
}

xlink_status_t xlink_directory_observe(xlink_directory_t* directory,
                                       const xlink_msg_t* message,
                                       uint32_t now_ms) {
    if (directory == NULL || directory->entries == NULL || message == NULL ||
        message->payload == NULL || message->type != XLINK_EVENT ||
        message->source == 0U || message->source > XLINK_UNICAST_MAX ||
        message->session == 0U) {
        return XLINK_INVALID;
    }
    if (message->port == XLINK_PORT_ANNOUNCE) {
        return announce(directory, message, now_ms);
    }
    if (message->port != XLINK_PORT_HEARTBEAT) {
        return XLINK_NOT_FOUND;
    }
    if (message->payload_len != XLINK_HEARTBEAT_SIZE) {
        return XLINK_INVALID;
    }
    xlink_directory_entry_t* entry =
        find_address(directory, message->source, now_ms);
    if (entry == NULL || !entry->announced ||
        entry->session != message->session) {
        return XLINK_NOT_FOUND;
    }
    entry->health.uptime_ms = xlink_get32(message->payload);
    entry->health.application_state = message->payload[4];
    entry->health.health = message->payload[5];
    entry->last_seen_ms = now_ms;
    return XLINK_OK;
}
#endif
