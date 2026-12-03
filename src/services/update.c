/**
 * \file            update.c
 * \brief           Durable sequential writes and authenticated boot selection
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include "services_internal.h"

#include "../codec/bytes.h"

#include <string.h>

#if XLINK_HAS_OTA
static bool valid_state(const xlink_update_state_t* s, uint32_t capacity) {
    if (s->phase == XLINK_UPDATE_EMPTY) {
        return s->id == 0U && s->committed == 0U && s->total == 0U;
    }
    if (s->phase > XLINK_UPDATE_ABORTED || s->id == 0U || s->total == 0U ||
        s->committed > s->total || s->total > capacity) {
        return false;
    }
    return (s->phase != XLINK_UPDATE_VERIFIED &&
            s->phase != XLINK_UPDATE_SELECTED) ||
           s->committed == s->total;
}

static xlink_status_t begin(const xlink_update_t* update,
                            xlink_update_state_t* state, uint32_t id,
                            uint32_t total) {
    if (id == 0U || total == 0U || total > update->capacity) {
        return XLINK_INVALID;
    }
    if (id == state->id) {
        return state->total == total && state->phase != XLINK_UPDATE_ABORTED
                   ? XLINK_OK
                   : XLINK_DENIED;
    }
    if (state->phase == XLINK_UPDATE_WRITING ||
        state->phase == XLINK_UPDATE_VERIFIED) {
        return XLINK_BUSY;
    }
    if (update->ops->prepare == NULL || update->ops->save == NULL) {
        return XLINK_UNSUPPORTED;
    }
    /* Prepare touches only a staging area and may be retried after power loss
     * between preparation and the atomic checkpoint. */
    xlink_status_t err = update->ops->prepare(update->context, id, total);
    if (err == XLINK_OK) {
        *state = (xlink_update_state_t){
            .id = id, .total = total, .phase = XLINK_UPDATE_WRITING};
        err = update->ops->save(update->context, state);
    }
    return err;
}

static xlink_status_t verify_duplicate(const xlink_update_t* update,
                                       uint32_t offset, const uint8_t* data,
                                       size_t size) {
    if (update->ops->read == NULL) {
        return XLINK_UNSUPPORTED;
    }
    uint8_t cached[16];
    while (size != 0U) {
        size_t count = size < sizeof(cached) ? size : sizeof(cached);
        xlink_status_t err =
            update->ops->read(update->context, offset, cached, count);
        if (err != XLINK_OK) {
            return err;
        }
        if (memcmp(cached, data, count) != 0) {
            return XLINK_CORRUPT;
        }
        offset += (uint32_t)count;
        data += count;
        size -= count;
    }
    return XLINK_OK;
}

static xlink_status_t write_chunk(const xlink_update_t* update,
                                  xlink_update_state_t* state, uint32_t offset,
                                  const uint8_t* data, size_t size) {
    if (state->phase != XLINK_UPDATE_WRITING) {
        return XLINK_DENIED;
    }
    if (size == 0U || offset > state->committed ||
        size > state->total - offset) {
        return XLINK_INVALID;
    }
    if (offset < state->committed) {
        if (size > state->committed - offset) {
            return XLINK_INVALID;
        }
        return verify_duplicate(update, offset, data, size);
    }
    if (update->ops->write == NULL || update->ops->save == NULL) {
        return XLINK_UNSUPPORTED;
    }
    xlink_status_t err =
        update->ops->write(update->context, offset, data, size);
    if (err == XLINK_OK) {
        /* The RPC exposes only durably checkpointed bytes. The provider must
         * tolerate replaying an identical write if checkpointing failed. */
        state->committed += (uint32_t)size;
        err = update->ops->save(update->context, state);
    }
    return err;
}

static xlink_status_t finish(const xlink_update_t* update,
                             xlink_update_state_t* state) {
    if (state->phase == XLINK_UPDATE_VERIFIED ||
        state->phase == XLINK_UPDATE_SELECTED) {
        return XLINK_OK;
    }
    if (state->phase != XLINK_UPDATE_WRITING ||
        state->committed != state->total) {
        return XLINK_INVALID;
    }
    if (update->ops->verify == NULL || update->ops->save == NULL) {
        return XLINK_UNSUPPORTED;
    }
    xlink_status_t err =
        update->ops->verify(update->context, state->id, state->total);
    if (err == XLINK_OK) {
        state->phase = XLINK_UPDATE_VERIFIED;
        err = update->ops->save(update->context, state);
    }
    return err;
}

static xlink_status_t select_image(const xlink_update_t* update,
                                   xlink_update_state_t* state) {
    if (state->phase == XLINK_UPDATE_SELECTED) {
        return XLINK_OK;
    }
    if (state->phase != XLINK_UPDATE_VERIFIED) {
        return XLINK_DENIED;
    }
    if (update->ops->select == NULL) {
        return XLINK_UNSUPPORTED;
    }
    state->phase = XLINK_UPDATE_SELECTED;
    return update->ops->select(update->context, state);
}

static xlink_status_t read_progress(const xlink_update_state_t* state,
                                    uint8_t* reply, size_t capacity,
                                    size_t* length) {
    if (capacity < 13U) {
        return XLINK_NO_SPACE;
    }
    reply[0] = state->phase;
    xlink_put32(reply + 1, state->id);
    xlink_put32(reply + 5, state->total);
    xlink_put32(reply + 9, state->committed);
    *length = 13;
    return XLINK_OK;
}

xlink_status_t xlink_update_dispatch(const xlink_update_t* update,
                                     const xlink_msg_t* request, uint8_t* reply,
                                     size_t capacity, size_t* length) {
    if (update == NULL || update->ops == NULL) {
        return XLINK_UNSUPPORTED;
    }
    const xlink_update_ops_t* ops = update->ops;
    const uint8_t* data = request->payload;
    size_t size = request->payload_len;
    uint16_t port = request->port;
    if (port == XLINK_PORT_ENTER_BOOT) {
        if (size != 0U) {
            return XLINK_INVALID;
        }
        return ops->enter_boot != NULL ? ops->enter_boot(update->context)
                                       : XLINK_UNSUPPORTED;
    }
    if ((port == XLINK_PORT_UPDATE_BEGIN && size != 8U) ||
        (port == XLINK_PORT_UPDATE_WRITE && size <= 8U) ||
        (port == XLINK_PORT_UPDATE_PROGRESS && size != 0U) ||
        (port >= XLINK_PORT_UPDATE_FINISH && size != 4U)) {
        return XLINK_INVALID;
    }
    if (ops->load == NULL) {
        return XLINK_UNSUPPORTED;
    }
    xlink_update_state_t state;
    xlink_status_t err = ops->load(update->context, &state);
    if (err != XLINK_OK) {
        return err;
    }
    if (!valid_state(&state, update->capacity)) {
        return XLINK_CORRUPT;
    }
    if (port == XLINK_PORT_UPDATE_PROGRESS) {
        return read_progress(&state, reply, capacity, length);
    }
    uint32_t id = xlink_get32(data);
    if (port == XLINK_PORT_UPDATE_BEGIN) {
        return begin(update, &state, id, xlink_get32(data + 4));
    }
    if (id == 0U || state.id != id) {
        return XLINK_NOT_FOUND;
    }
    switch (port) {
        case XLINK_PORT_UPDATE_WRITE:
            return write_chunk(update, &state, xlink_get32(data + 4), data + 8,
                               size - 8U);
        case XLINK_PORT_UPDATE_FINISH:
            return finish(update, &state);
        case XLINK_PORT_UPDATE_ACTIVATE:
            return select_image(update, &state);
        case XLINK_PORT_UPDATE_ABORT:
            if (state.phase == XLINK_UPDATE_SELECTED) {
                return XLINK_DENIED;
            }
            if (state.phase == XLINK_UPDATE_ABORTED) {
                return XLINK_OK;
            }
            state.phase = XLINK_UPDATE_ABORTED;
            return ops->save != NULL ? ops->save(update->context, &state)
                                     : XLINK_UNSUPPORTED;
        case XLINK_PORT_UPDATE_RESULT:
            if (capacity == 0U) {
                return XLINK_NO_SPACE;
            }
            if (ops->result == NULL) {
                return XLINK_UNSUPPORTED;
            }
            err = ops->result(update->context, id, reply);
            if (err == XLINK_OK) {
                *length = 1U;
            }
            return err;
        default:
            return XLINK_NOT_FOUND;
    }
}
#endif
