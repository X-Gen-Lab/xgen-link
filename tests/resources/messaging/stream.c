/**
 * \file            stream.c
 * \brief           Execute a bounded transfer in the presence of lost feedback
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <xlink/messaging/stream.h>

static xlink_stream_t s_sender, s_receiver;
static xlink_messaging_identity_t s_sender_ids, s_receiver_ids;
static uint8_t s_pending[2], s_duplicate[2], s_to_sender_data[2];
static uint8_t s_to_receiver_data[2], s_store[4];
static uint8_t s_writes, s_finishes, s_data_acks, s_fin_acks;

static xlink_status_t ingress(void* context,
                              const xlink_canonical_record_t* record,
                              uint64_t now_us) {
    return xlink_stream_accept(context, record, now_us);
}

static xlink_messaging_local_t s_to_sender = {
    .accept = ingress,
    .context = &s_sender,
    .payload = s_to_sender_data,
    .capacity = sizeof(s_to_sender_data),
};
static xlink_messaging_local_t s_to_receiver = {
    .accept = ingress,
    .context = &s_receiver,
    .payload = s_to_receiver_data,
    .capacity = sizeof(s_to_receiver_data),
};

static xlink_status_t receive_feedback(void* context,
                                       const xlink_canonical_record_t* record,
                                       uint64_t deadline_us) {
    /* A copying driver can complete its send even when the far end sees no
     * frame. Drop one cumulative DATA acknowledgment and one FIN reply. */
    if (record->code == XLINK_CANONICAL_STREAM_ACK &&
        record->identity.stream.offset == 2U &&
        record->identity.stream.limit == 2U && ++s_data_acks == 1U) {
        return XLINK_OK;
    }
    if (record->code == XLINK_CANONICAL_STREAM_FIN_ACK && ++s_fin_acks == 1U) {
        return XLINK_OK;
    }
    return xlink_messaging_local_send(context, record, deadline_us);
}

static xlink_status_t write(void* context, uint32_t offset, const uint8_t* data,
                            uint16_t size) {
    uint8_t* store = context;
    if (size != 2U || (offset != 0U && offset != 2U)) {
        return XLINK_INVALID;
    }
    store[offset] = data[0];
    store[offset + 1U] = data[1];
    ++s_writes;
    return XLINK_OK;
}

static xlink_status_t finish(void* context, uint32_t total) {
    const uint8_t* store = context;
    if (total != sizeof(s_store) || s_writes != 2U || store[0] != 0x11U ||
        store[1] != 0x12U || store[2] != 0x13U || store[3] != 0x14U) {
        return XLINK_INVALID;
    }
    ++s_finishes;
    return XLINK_OK;
}

static const xlink_stream_receive_t s_storage = {.write = write,
                                                 .finish = finish};
static const xlink_stream_config_t s_sender_config = {
    .identity = &s_sender_ids,
    .send = xlink_messaging_local_send,
    .send_context = &s_to_receiver,
    .buffer = s_pending,
    .local = {.generation = 7, .node = 20, .endpoint = 50},
    .remote = {.generation = 9, .node = 21, .endpoint = 51},
    .stream_id = 0,
    .total = sizeof(s_store),
    .window = 2,
    .initial_credit = 2,
    .retry_us = 5,
    .idle_us = 20,
    .residence_us = 4,
    .history_us = 25,
    .max_block = sizeof(s_pending),
    .domain = 1,
    .traffic_class = 3,
    .max_attempts = 3,
};
static const xlink_stream_config_t s_receiver_config = {
    .identity = &s_receiver_ids,
    .send = receive_feedback,
    .send_context = &s_to_sender,
    .receive = &s_storage,
    .receive_context = s_store,
    .buffer = s_duplicate,
    .local = {.generation = 9, .node = 21, .endpoint = 51},
    .remote = {.generation = 7, .node = 20, .endpoint = 50},
    .stream_id = 0,
    .total = sizeof(s_store),
    .window = 2,
    .initial_credit = 2,
    .retry_us = 5,
    .idle_us = 20,
    .residence_us = 4,
    .history_us = 25,
    .max_block = sizeof(s_duplicate),
    .domain = 1,
    .traffic_class = 3,
    .max_attempts = 3,
};

static bool progressed(uint32_t next, uint32_t limit,
                       xlink_stream_phase_t phase) {
    xlink_stream_progress_t report;
    return xlink_stream_progress(&s_sender, &report) == XLINK_OK &&
           report.next == next && report.limit == limit &&
           report.phase == phase &&
           report.outcome ==
               (phase == XLINK_STREAM_FINISHED ? XLINK_OK : XLINK_BUSY);
}

static bool deliver_to_receiver(uint64_t now_us) {
    xlink_status_t status = xlink_messaging_local_step(&s_to_receiver, now_us);
    return status == XLINK_OK || status == XLINK_DUPLICATE;
}

int main(void) {
    if (xlink_stream_init(&s_sender, &s_sender_config) != XLINK_OK ||
        xlink_stream_init(&s_receiver, &s_receiver_config) != XLINK_OK ||
        xlink_stream_open(&s_sender, 0) != XLINK_OK ||
        xlink_stream_step(&s_sender, 0) != XLINK_OK ||
        !deliver_to_receiver(1) ||
        xlink_stream_step(&s_receiver, 1) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 2) != XLINK_OK ||
        !progressed(0, 2, XLINK_STREAM_ACTIVE)) {
        return 1;
    }

    uint8_t data[] = {0x11, 0x12};
    if (xlink_stream_write(&s_sender, data, sizeof(data), 2) != XLINK_OK) {
        return 2;
    }
    data[0] = 0;
    if (xlink_stream_step(&s_sender, 2) != XLINK_OK ||
        !deliver_to_receiver(3) || s_writes != 1U ||
        xlink_stream_step(&s_receiver, 3) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 4) != XLINK_NOT_FOUND ||
        xlink_stream_step(&s_sender, 7) != XLINK_OK ||
        !deliver_to_receiver(8) || s_writes != 1U ||
        xlink_stream_step(&s_receiver, 8) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 9) != XLINK_OK ||
        s_data_acks != 2U || !progressed(2, 2, XLINK_STREAM_ACTIVE)) {
        return 3;
    }

    data[0] = 0x13;
    data[1] = 0x14;
    if (xlink_stream_write(&s_sender, data, sizeof(data), 9) != XLINK_BUSY ||
        xlink_stream_grant(&s_receiver, 4, 9) != XLINK_OK ||
        xlink_stream_step(&s_receiver, 9) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 10) != XLINK_OK ||
        xlink_stream_write(&s_sender, data, sizeof(data), 10) != XLINK_OK ||
        xlink_stream_step(&s_sender, 10) != XLINK_OK ||
        !deliver_to_receiver(11) ||
        xlink_stream_step(&s_receiver, 11) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 12) != XLINK_OK ||
        !progressed(4, 4, XLINK_STREAM_ACTIVE)) {
        return 4;
    }
    if (xlink_stream_finish(&s_sender, 12) != XLINK_OK ||
        xlink_stream_step(&s_sender, 12) != XLINK_OK ||
        !deliver_to_receiver(13) ||
        xlink_stream_step(&s_receiver, 13) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 14) != XLINK_NOT_FOUND ||
        xlink_stream_step(&s_sender, 17) != XLINK_OK ||
        !deliver_to_receiver(18) ||
        xlink_stream_step(&s_receiver, 18) != XLINK_OK ||
        xlink_messaging_local_step(&s_to_sender, 19) != XLINK_OK ||
        s_writes != 2U || s_finishes != 1U || s_fin_acks != 2U ||
        !progressed(4, 4, XLINK_STREAM_FINISHED)) {
        return 5;
    }
    if (xlink_stream_deinit(&s_receiver, 37) != XLINK_BUSY ||
        xlink_stream_deinit(&s_receiver, 50) != XLINK_OK ||
        xlink_stream_deinit(&s_sender, 50) != XLINK_OK) {
        return 6;
    }
    return 0;
}
