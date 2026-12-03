/**
 * \file            port.c
 * \brief           Node identity allocation and deferred local delivery
 * \author          X-Gen Lab
 * \version         2.1.0
 * \date            2026-12-03
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/messaging/port.h>

#include <string.h>

xlink_status_t xlink_messaging_claim(xlink_messaging_identity_t* identity,
                                     uint64_t* message_id,
                                     uint64_t* transaction_id) {
    if (!identity || !message_id || message_id == transaction_id) {
        return XLINK_INVALID;
    }
    if (identity->message_exhausted ||
        (transaction_id && identity->transaction_exhausted)) {
        return XLINK_EXHAUSTED;
    }
    *message_id = identity->next_message_id;
    if (identity->next_message_id == UINT64_MAX) {
        identity->message_exhausted = true;
    } else {
        ++identity->next_message_id;
    }
    if (transaction_id) {
        *transaction_id = identity->next_transaction_id;
        if (identity->next_transaction_id == UINT64_MAX) {
            identity->transaction_exhausted = true;
        } else {
            ++identity->next_transaction_id;
        }
    }
    return XLINK_OK;
}

xlink_status_t
xlink_messaging_local_send(void* context,
                           const xlink_canonical_record_t* record,
                           uint64_t deadline_us) {
    xlink_messaging_local_t* mailbox = context;
    if (!mailbox || !mailbox->accept || !record || !deadline_us ||
        (mailbox->capacity && !mailbox->payload) ||
        (record->payload_size && !record->payload)) {
        return XLINK_INVALID;
    }
    if (mailbox->pending || mailbox->dispatching) {
        return XLINK_BUSY;
    }
    if (record->payload_size > mailbox->capacity) {
        return XLINK_NO_SPACE;
    }
    if (record->payload_size) {
        memcpy(mailbox->payload, record->payload, record->payload_size);
    }
    mailbox->record = *record;
    mailbox->record.payload = record->payload_size ? mailbox->payload : NULL;
    mailbox->deadline_us = deadline_us;
    mailbox->pending = true;
    return XLINK_OK;
}

xlink_status_t xlink_messaging_local_step(xlink_messaging_local_t* mailbox,
                                          uint64_t now_us) {
    if (!mailbox || !mailbox->accept) {
        return XLINK_INVALID;
    }
    if (mailbox->dispatching) {
        return XLINK_BUSY;
    }
    if (!mailbox->pending) {
        return XLINK_NOT_FOUND;
    }
    if (now_us >= mailbox->deadline_us) {
        mailbox->pending = false;
        return XLINK_TIMEOUT;
    }
    mailbox->dispatching = true;
    xlink_status_t status =
        mailbox->accept(mailbox->context, &mailbox->record, now_us);
    mailbox->dispatching = false;
    mailbox->pending = status == XLINK_BUSY;
    return status;
}
