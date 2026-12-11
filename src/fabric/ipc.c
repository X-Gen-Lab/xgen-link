/**
 * \file            ipc.c
 * \brief           Guarded record COPY with one pinned receive slot
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/fabric/ipc.h>

#include "../transport/record_internal.h"
#include "identity_internal.h"
#include "storage_internal.h"

static xlink_status_t enter(xlink_fabric_ipc_t* channel, uint64_t generation) {
    if (!channel || !generation) {
        return XLINK_INVALID;
    }
    if (!channel->sync.try_enter) {
        return channel->generation ? XLINK_DENIED : XLINK_INVALID;
    }
    if (!channel->sync.try_enter(channel->sync.context)) {
        return XLINK_BUSY;
    }
    if (!channel->config || channel->generation != generation) {
        channel->sync.leave(channel->sync.context);
        return XLINK_DENIED;
    }
    return XLINK_OK;
}

static xlink_status_t leave(xlink_fabric_ipc_t* channel,
                            xlink_status_t status) {
    channel->sync.leave(channel->sync.context);
    return status;
}

xlink_status_t xlink_fabric_ipc_init(xlink_fabric_ipc_t* channel,
                                     const xlink_fabric_ipc_config_t* config) {
    if (!channel || !config || !config->generation || !config->capacity ||
        !config->max_record || !config->slots || !config->payload ||
        !config->sync.try_enter || !config->sync.leave ||
        !xlink_fabric_domain_valid(&config->source) ||
        !xlink_fabric_domain_valid(&config->target) ||
        xlink_fabric_same_domain(&config->source, &config->target) ||
        (config->mode != XLINK_FABRIC_FIFO &&
         (config->mode != XLINK_FABRIC_LATEST || config->capacity != 1))) {
        return XLINK_INVALID;
    }
    if (channel->config) {
        return XLINK_BUSY;
    }
    if (config->generation <= channel->generation) {
        return XLINK_DENIED;
    }
    if (SIZE_MAX / config->capacity < sizeof(*config->slots) ||
        config->capacity > config->payload_bytes / config->max_record) {
        return XLINK_NO_SPACE;
    }
    if (!xlink_fabric_storage_valid(
            channel, sizeof(*channel), config, sizeof(*config), config->slots,
            (size_t)config->capacity * sizeof(*config->slots), config->payload,
            (size_t)config->capacity * config->max_record)) {
        return XLINK_INVALID;
    }
    *channel = (xlink_fabric_ipc_t){.config = config,
                                    .sync = config->sync,
                                    .generation = config->generation,
                                    .accepting = true};
    return XLINK_OK;
}

static uint8_t* payload(const xlink_fabric_ipc_config_t* config,
                        uint16_t index) {
    return config->payload + (size_t)index * config->max_record;
}

static uint16_t tail(const xlink_fabric_ipc_t* channel) {
    uint16_t to_end = channel->config->capacity - channel->head;
    return channel->count < to_end ? channel->head + channel->count
                                   : channel->count - to_end;
}

static bool matches(const xlink_fabric_ipc_config_t* config,
                    const xlink_fabric_domain_identity_t* source,
                    const xlink_fabric_domain_identity_t* target) {
    return xlink_fabric_same_instance(&config->source, source) &&
           xlink_fabric_same_instance(&config->target, target);
}

xlink_status_t xlink_fabric_ipc_submit(void* context,
                                       const xlink_record_t* record,
                                       uint64_t now_us) {
    const xlink_fabric_ipc_sender_t* sender = context;
    if (!sender) {
        return XLINK_INVALID;
    }
    xlink_fabric_ipc_t* channel = sender->channel;
    xlink_status_t status = enter(channel, sender->generation);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_ipc_config_t* config = channel->config;
    if (!channel->accepting ||
        !matches(config, &sender->source, &sender->target)) {
        return leave(channel, XLINK_DENIED);
    }
    /* Caller time samples can arrive out of order with mediated producers.
     * Use the later observation to check age and never renew a deadline. */
    if (now_us > channel->sent_at) {
        channel->sent_at = now_us;
    }
    status = xlink_record_check(record, config->max_record, channel->sent_at);
    if (status != XLINK_OK) {
        return leave(channel, status);
    }

    bool full = channel->count == config->capacity;
    if (full && (config->mode == XLINK_FABRIC_FIFO || channel->claimed)) {
        return leave(channel, XLINK_BUSY);
    }
    uint16_t index = full ? channel->head : tail(channel);
    memcpy(payload(config, index), record->data, record->size);
    config->slots[index] =
        (xlink_fabric_ipc_slot_t){.first_us = record->first_us,
                                  .deadline_us = record->deadline_us,
                                  .size = record->size};
    if (!full) {
        ++channel->count;
    }

    xlink_fabric_ipc_notify_fn notify = config->notify;
    void* notify_context = config->notify_context;
    leave(channel, XLINK_OK);
    if (notify) {
        notify(notify_context, sender->generation);
    }
    return XLINK_OK;
}

static void pop(xlink_fabric_ipc_t* channel) {
    channel->head =
        channel->head == channel->config->capacity - 1 ? 0 : channel->head + 1;
    --channel->count;
}

static void settle(xlink_fabric_ipc_receiver_t* receiver) {
    xlink_fabric_ipc_t* channel = receiver->channel;
    if (receiver->outcome != XLINK_BUSY) {
        pop(channel);
    }
    channel->claimed = false;
    receiver->settling = false;
}

xlink_status_t xlink_fabric_ipc_rx_step(xlink_fabric_ipc_receiver_t* receiver,
                                        uint64_t now_us,
                                        xlink_record_accept_fn accept,
                                        void* context) {
    if (!receiver || !accept) {
        return XLINK_INVALID;
    }
    if (receiver->calling) {
        return XLINK_BUSY;
    }
    xlink_fabric_ipc_t* channel = receiver->channel;
    xlink_status_t status = enter(channel, receiver->generation);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_ipc_config_t* config = channel->config;
    if (!matches(config, &receiver->source, &receiver->target)) {
        return leave(channel, XLINK_DENIED);
    }
    if (receiver->settling) {
        settle(receiver);
    }
    if (now_us < channel->received_at) {
        return leave(channel, XLINK_INVALID);
    }
    channel->received_at = now_us;
    if (!channel->count) {
        return leave(channel, XLINK_NOT_FOUND);
    }
    if (channel->claimed) {
        return leave(channel, XLINK_BUSY);
    }

    const xlink_fabric_ipc_slot_t* slot = &config->slots[channel->head];
    if (slot->first_us > now_us) {
        /* The producer may publish after the owner sampled its clock. */
        return leave(channel, XLINK_BUSY);
    }
    if (now_us >= slot->deadline_us) {
        pop(channel);
        return leave(channel, XLINK_TIMEOUT);
    }

    const xlink_record_t record = {.data = payload(config, channel->head),
                                   .size = slot->size,
                                   .first_us = slot->first_us,
                                   .deadline_us = slot->deadline_us};
    channel->claimed = true;
    leave(channel, XLINK_OK);
    receiver->calling = true;
    status = accept(context, &record);
    receiver->calling = false;
    receiver->outcome = status;
    receiver->settling = true;

    /* Never offer a completed record twice if the guard is contended. */
    if (enter(channel, receiver->generation) == XLINK_OK) {
        settle(receiver);
        leave(channel, XLINK_OK);
    }
    return status;
}

xlink_status_t xlink_fabric_ipc_pending(xlink_fabric_ipc_t* channel,
                                        uint64_t generation, uint16_t* count) {
    if (!count) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(channel, generation);
    if (status != XLINK_OK) {
        return status;
    }
    *count = channel->count;
    return leave(channel, XLINK_OK);
}

xlink_status_t xlink_fabric_ipc_quiesce(xlink_fabric_ipc_t* channel,
                                        uint64_t generation) {
    xlink_status_t status = enter(channel, generation);
    if (status != XLINK_OK) {
        return status;
    }
    channel->accepting = false;
    return leave(channel, XLINK_OK);
}

xlink_status_t xlink_fabric_ipc_retire(xlink_fabric_ipc_t* channel,
                                       uint64_t generation, bool discard,
                                       xlink_fabric_ipc_fence_fn fence,
                                       void* context) {
    if (!fence) {
        return XLINK_INVALID;
    }
    xlink_status_t status = enter(channel, generation);
    if (status != XLINK_OK) {
        return status;
    }
    if (channel->accepting) {
        return leave(channel, XLINK_DENIED);
    }
    if (!discard && channel->count) {
        return leave(channel, XLINK_BUSY);
    }
    leave(channel, XLINK_OK);

    status = fence(context, generation);
    if (status != XLINK_OK) {
        return status;
    }
    status = enter(channel, generation);
    if (status != XLINK_OK) {
        return status;
    }
    const xlink_fabric_sync_t sync = channel->sync;
    channel->sync = (xlink_fabric_sync_t){0};
    channel->config = NULL;
    channel->head = 0;
    channel->count = 0;
    channel->claimed = false;
    sync.leave(sync.context);
    return XLINK_OK;
}
