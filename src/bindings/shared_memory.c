/**
 * \file            shared_memory.c
 * \brief           Address-independent shared ring with release/acquire cursors
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/shared_memory.h>

#include <limits.h>
#include <stdatomic.h>
#include <string.h>

_Static_assert(
    UINT_MAX == UINT32_MAX && ATOMIC_INT_LOCK_FREE == 2,
    "shared memory requires always lock-free 32-bit unsigned atomics");

#define SHM_SIGNATURE UINT32_C(0x584c534d)
#define SHM_VERSION   1U

/* Only native integers, address-independent atomics and packet bytes cross
 * mappings. Position spans two laps so all N slots, including N=1, are usable.
 */
typedef struct {
    uint32_t signature;
    uint32_t version;
    uint32_t header_bytes;
    uint32_t slots;
    uint32_t mtu;
    atomic_uint published;
    atomic_uint released;
} shared_header_t;

xlink_status_t xlink_shm_requirements(uint32_t slots, uint32_t mtu,
                                      size_t* bytes, size_t* alignment) {
    if (slots == 0U || slots > UINT32_MAX / 2U || mtu == 0U || bytes == NULL ||
        alignment == NULL) {
        return XLINK_INVALID;
    }
    size_t width = (size_t)mtu;
    if ((uint32_t)width != mtu || width > SIZE_MAX - sizeof(uint32_t)) {
        return XLINK_NO_SPACE;
    }
    size_t stride = sizeof(uint32_t) + width;
    if (slots > (SIZE_MAX - sizeof(shared_header_t)) / stride) {
        return XLINK_NO_SPACE;
    }
    *bytes = sizeof(shared_header_t) + (size_t)slots * stride;
    *alignment = _Alignof(shared_header_t);
    return XLINK_OK;
}

xlink_status_t xlink_shm_format(void* region, size_t bytes, uint32_t slots,
                                uint32_t mtu) {
    size_t required, alignment;
    xlink_status_t status =
        xlink_shm_requirements(slots, mtu, &required, &alignment);
    if (status != XLINK_OK) {
        return status;
    }
    if (region == NULL || (uintptr_t)region % alignment != 0U) {
        return XLINK_INVALID;
    }
    if (bytes < required) {
        return XLINK_NO_SPACE;
    }
    shared_header_t* header = region;
    header->version = SHM_VERSION;
    header->header_bytes = sizeof(*header);
    header->slots = slots;
    header->mtu = mtu;
    atomic_init(&header->published, 0U);
    atomic_init(&header->released, 0U);
    header->signature = SHM_SIGNATURE;
    return XLINK_OK;
}

xlink_status_t xlink_shm_attach(xlink_shm_t* port, void* region, size_t bytes,
                                uint32_t neighbor, xlink_shm_role_t role) {
    if (port == NULL || region == NULL ||
        (uintptr_t)region % _Alignof(shared_header_t) != 0U ||
        (role != XLINK_SHM_PRODUCER && role != XLINK_SHM_CONSUMER)) {
        return XLINK_INVALID;
    }
    if (bytes < sizeof(shared_header_t)) {
        return XLINK_NO_SPACE;
    }
    shared_header_t* header = region;
    if (header->signature != SHM_SIGNATURE) {
        return XLINK_CORRUPT;
    }
    if (header->version != SHM_VERSION ||
        header->header_bytes != sizeof(*header)) {
        return XLINK_UNSUPPORTED;
    }
    size_t required, alignment;
    if (xlink_shm_requirements(header->slots, header->mtu, &required,
                               &alignment) != XLINK_OK) {
        return XLINK_CORRUPT;
    }
    if (bytes < required) {
        return XLINK_NO_SPACE;
    }
    *port = (xlink_shm_t){.region = region,
                          .stride = sizeof(uint32_t) + (size_t)header->mtu,
                          .slots = header->slots,
                          .mtu = header->mtu,
                          .neighbor = neighbor,
                          .role = role};
    return XLINK_OK;
}

static unsigned next_position(unsigned position, uint32_t slots) {
    return position + 1U == slots * 2U ? 0U : position + 1U;
}

static uint8_t* slot_at(xlink_shm_t* port, unsigned position) {
    size_t index = position < port->slots ? position : position - port->slots;
    return (uint8_t*)port->region + sizeof(shared_header_t) +
           index * port->stride;
}

xlink_status_t xlink_shm_send(void* context, uint32_t next_hop,
                              const uint8_t* packet, size_t size,
                              uint8_t priority) {
    xlink_shm_t* port = context;
    if (port == NULL || port->region == NULL ||
        port->role != XLINK_SHM_PRODUCER || packet == NULL || size == 0U ||
        priority > 7U) {
        return XLINK_INVALID;
    }
    if (next_hop != port->neighbor) {
        return XLINK_NOT_FOUND;
    }
    if (size > port->mtu) {
        return XLINK_NO_SPACE;
    }
    shared_header_t* header = port->region;
    unsigned write_pos =
        atomic_load_explicit(&header->published, memory_order_relaxed);
    unsigned read_pos =
        atomic_load_explicit(&header->released, memory_order_acquire);
    if (write_pos >= port->slots * 2U || read_pos >= port->slots * 2U) {
        return XLINK_CORRUPT;
    }
    unsigned opposite = read_pos < port->slots ? read_pos + port->slots
                                               : read_pos - port->slots;
    if (write_pos == opposite) {
        return XLINK_BUSY;
    }
    uint8_t* slot = slot_at(port, write_pos);
    uint32_t packet_size = (uint32_t)size;
    memcpy(slot, &packet_size, sizeof(packet_size));
    memcpy(slot + sizeof(packet_size), packet, size);
    atomic_store_explicit(&header->published,
                          next_position(write_pos, port->slots),
                          memory_order_release);
    return XLINK_OK;
}

xlink_status_t xlink_shm_receive(xlink_shm_t* port, size_t budget,
                                 xlink_link_receive_fn receive, void* context,
                                 size_t* retired) {
    if (port == NULL || port->region == NULL ||
        port->role != XLINK_SHM_CONSUMER || receive == NULL ||
        retired == NULL) {
        return XLINK_INVALID;
    }
    *retired = 0U;
    if (port->receiving) {
        return XLINK_BUSY;
    }
    port->receiving = true;
    shared_header_t* header = port->region;
    unsigned read_pos =
        atomic_load_explicit(&header->released, memory_order_relaxed);
    xlink_status_t status = XLINK_OK;
    while (*retired < budget) {
        unsigned write_pos =
            atomic_load_explicit(&header->published, memory_order_acquire);
        if (write_pos >= port->slots * 2U || read_pos >= port->slots * 2U) {
            status = XLINK_CORRUPT;
            break;
        }
        if (read_pos == write_pos) {
            break;
        }
        uint8_t* slot = slot_at(port, read_pos);
        uint32_t size;
        memcpy(&size, slot, sizeof(size));
        status =
            size > 0U && size <= port->mtu
                ? receive(context, port->neighbor, slot + sizeof(size), size)
                : XLINK_CORRUPT;
        if (status == XLINK_BUSY) {
            break;
        }
        /* The callback's final read precedes release of this slot to TX. */
        read_pos = next_position(read_pos, port->slots);
        atomic_store_explicit(&header->released, read_pos,
                              memory_order_release);
        ++*retired;
        if (status != XLINK_OK) {
            break;
        }
    }
    port->receiving = false;
    return status;
}
