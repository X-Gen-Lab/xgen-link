/**
 * \file            ipc.c
 * \brief           POSIX IPC record slots and process-owned leases
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xlink/ports/linux/ipc.h>

#include "../../src/transport/record_internal.h"

#if ATOMIC_INT_LOCK_FREE != 2 || UINT_MAX != UINT32_MAX
#error "The Linux IPC component requires lock-free native 32-bit atomics"
#endif

#define IPC_FORMAT UINT32_C(0x584c4901)

enum { INITIALIZER = 0 };

typedef struct {
    uint64_t generation;
    _Atomic unsigned signature;
    _Atomic unsigned produced;
    _Atomic unsigned consumed;
    uint16_t slots;
    uint16_t max_record;
} ipc_header_t;

typedef struct {
    uint64_t first_us;
    uint64_t deadline_us;
    uint16_t size;
    uint8_t data[];
} ipc_slot_t;

_Static_assert(sizeof(ipc_header_t) % _Alignof(ipc_slot_t) == 0,
               "IPC slots require an aligned header extent");

static xlink_status_t geometry(uint16_t slots, uint16_t max_record,
                               size_t* stride, size_t* bytes) {
    if (!slots || (slots & (slots - 1U)) || !max_record) {
        return XLINK_INVALID;
    }
    size_t alignment = _Alignof(ipc_slot_t);
    size_t one = offsetof(ipc_slot_t, data) + (size_t)max_record;
    one += (alignment - one % alignment) % alignment;
    if ((size_t)slots > (SIZE_MAX - sizeof(ipc_header_t)) / one) {
        return XLINK_NO_SPACE;
    }
    *stride = one;
    *bytes = sizeof(ipc_header_t) + one * slots;
    off_t offset = (off_t)*bytes;
    if (offset < 0 || (size_t)offset != *bytes) {
        return XLINK_NO_SPACE;
    }
    return XLINK_OK;
}

xlink_status_t xlink_linux_ipc_bytes(uint16_t slots, uint16_t max_record,
                                     size_t* bytes) {
    if (!bytes) {
        return XLINK_INVALID;
    }
    size_t stride, required;
    xlink_status_t status = geometry(slots, max_record, &stride, &required);
    if (status == XLINK_OK) {
        *bytes = required;
    }
    return status;
}

static xlink_status_t open_error(void) {
    switch (errno) {
        case EACCES:
            return XLINK_DENIED;
        case ENOENT:
            return XLINK_NOT_FOUND;
        case EEXIST:
        case EINTR:
            return XLINK_BUSY;
        default:
            return XLINK_IO;
    }
}

static xlink_status_t lock_at(int descriptor, short type, off_t position) {
    struct flock lock = {
        .l_type = type, .l_whence = SEEK_SET, .l_start = position, .l_len = 1};
    if (fcntl(descriptor, F_OFD_SETLK, &lock) == 0) {
        return XLINK_OK;
    }
    switch (errno) {
        case EACCES:
        case EAGAIN:
        case EINTR:
            return XLINK_BUSY;
        case EINVAL:
            return XLINK_UNSUPPORTED;
        default:
            return XLINK_IO;
    }
}

static bool valid_config(const xlink_linux_ipc_config_t* config) {
    if (!config || !config->name || config->name[0] != '/' ||
        !config->name[1] || !config->generation) {
        return false;
    }
    const char* name = config->name + 1;
    return strlen(name) <= NAME_MAX && !strchr(name, '/') &&
           strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

static xlink_status_t extent(int descriptor, size_t bytes) {
    struct stat info;
    if (fstat(descriptor, &info) < 0) {
        return XLINK_IO;
    }
    /* A delayed opener can hold an fd for a previously unlinked queue. */
    if (!info.st_nlink) {
        return XLINK_NOT_FOUND;
    }
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
        (info.st_mode & 0777) != 0600) {
        return XLINK_DENIED;
    }
    if (!info.st_size) {
        return XLINK_BUSY;
    }
    return info.st_size == (off_t)bytes ? XLINK_OK : XLINK_DENIED;
}

static xlink_status_t identity(const ipc_header_t* header,
                               const xlink_linux_ipc_config_t* config) {
    if (atomic_load_explicit(&header->signature, memory_order_acquire) !=
        IPC_FORMAT) {
        return XLINK_CORRUPT;
    }
    return header->generation == config->generation &&
                   header->max_record == config->max_record &&
                   header->slots == config->slot_count
               ? XLINK_OK
               : XLINK_DENIED;
}

static void initialize(ipc_header_t* header,
                       const xlink_linux_ipc_config_t* config) {
    atomic_init(&header->signature, 0U);
    atomic_init(&header->produced, 0U);
    atomic_init(&header->consumed, 0U);
    header->generation = config->generation;
    header->max_record = config->max_record;
    header->slots = config->slot_count;
    atomic_store_explicit(&header->signature, IPC_FORMAT, memory_order_release);
}

static xlink_status_t reserve(int descriptor, size_t bytes) {
    if (fchmod(descriptor, 0600) < 0 ||
        ftruncate(descriptor, (off_t)bytes) < 0) {
        return XLINK_IO;
    }
    /* A sparse object can fail with SIGBUS on the first record in a slot. */
    int result = posix_fallocate(descriptor, 0, (off_t)bytes);
    switch (result) {
        case 0:
            return XLINK_OK;
        case ENOSPC:
        case EDQUOT:
            return XLINK_NO_SPACE;
        case EOPNOTSUPP:
        case ENOSYS:
            return XLINK_UNSUPPORTED;
        case EINTR:
            return XLINK_BUSY;
        default:
            return XLINK_IO;
    }
}

static xlink_status_t acquire(xlink_linux_ipc_t* ipc,
                              const xlink_linux_ipc_config_t* config,
                              xlink_linux_ipc_role_t role, bool create) {
    if (!ipc || !valid_config(config) ||
        (role != XLINK_LINUX_IPC_PRODUCER &&
         role != XLINK_LINUX_IPC_CONSUMER)) {
        return XLINK_INVALID;
    }
    if (ipc->mapping) {
        return XLINK_BUSY;
    }
    size_t stride, bytes;
    xlink_status_t status =
        geometry(config->slot_count, config->max_record, &stride, &bytes);
    if (status != XLINK_OK) {
        return status;
    }
    int descriptor =
        shm_open(config->name,
                 O_RDWR | O_CLOEXEC | (create ? O_CREAT | O_EXCL : 0), 0600);
    if (descriptor < 0) {
        return open_error();
    }
    status = lock_at(descriptor, create ? F_WRLCK : F_RDLCK, INITIALIZER);
    if (status == XLINK_OK) {
        status = lock_at(descriptor, F_WRLCK, role);
    }
    if (status == XLINK_OK && create) {
        status = reserve(descriptor, bytes);
    }
    if (status == XLINK_OK) {
        status = extent(descriptor, bytes);
    }
    void* mapping = MAP_FAILED;
    if (status == XLINK_OK) {
        mapping = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED,
                       descriptor, 0);
        if (mapping == MAP_FAILED) {
            status = XLINK_IO;
        } else if (create) {
            initialize(mapping, config);
        } else {
            status = identity(mapping, config);
        }
    }
    if (status == XLINK_OK) {
        status = lock_at(descriptor, F_UNLCK, INITIALIZER);
    }
    if (status != XLINK_OK) {
        if (mapping != MAP_FAILED) {
            munmap(mapping, bytes);
        }
        if (create) {
            shm_unlink(config->name);
        }
        close(descriptor);
        return status;
    }
    *ipc = (xlink_linux_ipc_t){.mapping = mapping,
                               .bytes = bytes,
                               .stride = stride,
                               .slots = config->slot_count,
                               .max_record = config->max_record,
                               .descriptor = descriptor,
                               .role = role};
    return XLINK_OK;
}

xlink_status_t xlink_linux_ipc_create(xlink_linux_ipc_t* ipc,
                                      const xlink_linux_ipc_config_t* config,
                                      xlink_linux_ipc_role_t role) {
    return acquire(ipc, config, role, true);
}

xlink_status_t xlink_linux_ipc_attach(xlink_linux_ipc_t* ipc,
                                      const xlink_linux_ipc_config_t* config,
                                      xlink_linux_ipc_role_t role) {
    return acquire(ipc, config, role, false);
}

static ipc_slot_t* cell(const xlink_linux_ipc_t* ipc, unsigned position) {
    size_t index = position & (ipc->slots - 1U);
    uint8_t* start = ipc->mapping;
    return (ipc_slot_t*)(start + sizeof(ipc_header_t) + index * ipc->stride);
}

xlink_status_t xlink_linux_ipc_submit(void* context,
                                      const xlink_record_t* record,
                                      uint64_t now_us) {
    xlink_linux_ipc_t* ipc = context;
    if (!ipc || !ipc->mapping || now_us < ipc->now_us) {
        return XLINK_INVALID;
    }
    if (ipc->role != XLINK_LINUX_IPC_PRODUCER) {
        return XLINK_UNSUPPORTED;
    }
    ipc->now_us = now_us;
    xlink_status_t status = xlink_record_check(record, ipc->max_record, now_us);
    if (status != XLINK_OK) {
        return status;
    }
    ipc_header_t* header = ipc->mapping;
    unsigned written =
        atomic_load_explicit(&header->produced, memory_order_relaxed);
    unsigned read =
        atomic_load_explicit(&header->consumed, memory_order_acquire);
    unsigned outstanding = written - read;
    if (outstanding >= ipc->slots) {
        return outstanding == ipc->slots ? XLINK_BUSY : XLINK_CORRUPT;
    }
    ipc_slot_t* entry = cell(ipc, written);
    entry->first_us = record->first_us;
    entry->deadline_us = record->deadline_us;
    entry->size = record->size;
    memcpy(entry->data, record->data, record->size);
    atomic_store_explicit(&header->produced, written + 1U,
                          memory_order_release);
    return XLINK_OK;
}

xlink_status_t xlink_linux_ipc_rx_step(xlink_linux_ipc_t* ipc, uint64_t now_us,
                                       xlink_record_accept_fn accept,
                                       void* context) {
    if (!ipc || !ipc->mapping || !accept || now_us < ipc->now_us) {
        return XLINK_INVALID;
    }
    if (ipc->role != XLINK_LINUX_IPC_CONSUMER) {
        return XLINK_UNSUPPORTED;
    }
    if (ipc->calling) {
        return XLINK_BUSY;
    }
    ipc->now_us = now_us;
    ipc_header_t* header = ipc->mapping;
    unsigned read =
        atomic_load_explicit(&header->consumed, memory_order_relaxed);
    unsigned written =
        atomic_load_explicit(&header->produced, memory_order_acquire);
    if (written - read > ipc->slots) {
        return XLINK_CORRUPT;
    }
    if (written == read) {
        return XLINK_NOT_FOUND;
    }
    const ipc_slot_t* entry = cell(ipc, read);
    xlink_status_t status = XLINK_CORRUPT;
    if (entry->size && entry->size <= ipc->max_record &&
        entry->deadline_us > entry->first_us) {
        if (entry->first_us > now_us) {
            /* Publication can follow the caller's last clock sample. */
            return XLINK_BUSY;
        }
        status = XLINK_TIMEOUT;
        if (now_us < entry->deadline_us) {
            const xlink_record_t record = {.data = entry->data,
                                           .size = entry->size,
                                           .first_us = entry->first_us,
                                           .deadline_us = entry->deadline_us};
            ipc->calling = true;
            status = accept(context, &record);
            ipc->calling = false;
        }
    }
    if (status != XLINK_BUSY) {
        atomic_store_explicit(&header->consumed, read + 1U,
                              memory_order_release);
    }
    return status;
}

xlink_status_t xlink_linux_ipc_close(xlink_linux_ipc_t* ipc) {
    if (!ipc || !ipc->mapping) {
        return XLINK_INVALID;
    }
    if (ipc->calling) {
        return XLINK_BUSY;
    }
    if (munmap(ipc->mapping, ipc->bytes) < 0) {
        return XLINK_IO;
    }
    int closed = close(ipc->descriptor);
    *ipc = (xlink_linux_ipc_t){0};
    return closed ? XLINK_IO : XLINK_OK;
}

xlink_status_t xlink_linux_ipc_unlink(const xlink_linux_ipc_config_t* config) {
    if (!valid_config(config)) {
        return XLINK_INVALID;
    }
    size_t stride, bytes;
    xlink_status_t status =
        geometry(config->slot_count, config->max_record, &stride, &bytes);
    if (status != XLINK_OK) {
        return status;
    }
    int descriptor = shm_open(config->name, O_RDWR | O_CLOEXEC, 0);
    if (descriptor < 0) {
        return open_error();
    }
    for (off_t role = INITIALIZER;
         status == XLINK_OK && role <= XLINK_LINUX_IPC_CONSUMER; ++role) {
        status = lock_at(descriptor, F_WRLCK, role);
    }
    if (status == XLINK_OK) {
        status = extent(descriptor, bytes);
    }
    if (status == XLINK_OK) {
        void* mapping = mmap(NULL, bytes, PROT_READ, MAP_SHARED, descriptor, 0);
        if (mapping == MAP_FAILED) {
            status = XLINK_IO;
        } else {
            status = identity(mapping, config);
            munmap(mapping, bytes);
        }
    }
    if (status == XLINK_OK && shm_unlink(config->name) < 0) {
        status = open_error();
    }
    close(descriptor);
    return status;
}
