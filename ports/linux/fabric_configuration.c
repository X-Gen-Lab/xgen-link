/**
 * \file            fabric_configuration.c
 * \brief           Linux crash-consistent compare-and-store for Fabric
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <xlink/ports/linux/fabric_configuration.h>

#include "../../src/fabric/configuration_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    MAGIC_SIZE = 8,
    PARTICIPANT_AT = MAGIC_SIZE,
    PHASE_AT = PARTICIPANT_AT + 4,
    AUTHORITY_AT = PHASE_AT + 4,
    PLAN_AT = AUTHORITY_AT + 8,
    DIGEST_AT = PLAN_AT + PLAN_ID_WIRE_SIZE,
    DIGEST_SIZE = 32,
    JOURNAL_SIZE = DIGEST_AT + DIGEST_SIZE
};

static const uint8_t magic[MAGIC_SIZE] = {'X', 'L', 'I', 'N', 'K', 'C', '1', 0};
static const char current_name[] = "xlink-configuration.journal";
static const char staged_name[] = "xlink-configuration.journal.next";

static bool private_file(const struct stat* meta) {
    return S_ISREG(meta->st_mode) && meta->st_uid == geteuid() &&
           meta->st_nlink == 1 && (meta->st_mode & 0777) == 0600;
}

static xlink_status_t lock(const xlink_linux_configuration_journal_t* j,
                           int* result) {
    if (!j || j->directory_fd < 0 || !j->authority) {
        return XLINK_INVALID;
    }
    /* A new open description also serializes users sharing an inherited fd. */
    int fd = openat(j->directory_fd, ".",
                    O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return XLINK_IO;
    }
    struct stat meta;
    xlink_status_t status = XLINK_IO;
    if (fstat(fd, &meta) == 0) {
        if (!S_ISDIR(meta.st_mode) || meta.st_uid != geteuid() ||
            (meta.st_mode & 0077) != 0) {
            status = XLINK_DENIED;
        } else if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
            *result = fd;
            return XLINK_OK;
        } else if (errno == EWOULDBLOCK || errno == EINTR) {
            status = XLINK_BUSY;
        }
    }
    (void)close(fd);
    return status;
}

static bool checksum(const uint8_t record[JOURNAL_SIZE],
                     uint8_t out[DIGEST_SIZE]) {
    size_t size;
    return EVP_Q_digest(NULL, "SHA256", NULL, record, DIGEST_AT, out, &size) ==
               1 &&
           size == DIGEST_SIZE;
}

static xlink_status_t load_bytes(int dir, uint8_t bytes[JOURNAL_SIZE]) {
    int fd = openat(dir, current_name,
                    O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return errno == ENOENT ? XLINK_NOT_FOUND
                               : (errno == ELOOP ? XLINK_DENIED : XLINK_IO);
    }
    struct stat meta;
    xlink_status_t status = XLINK_OK;
    if (fstat(fd, &meta) != 0) {
        status = XLINK_IO;
    } else if (!private_file(&meta)) {
        status = XLINK_DENIED;
    } else if (meta.st_size != JOURNAL_SIZE) {
        status = XLINK_CORRUPT;
    }
    size_t copied = 0;
    while (status == XLINK_OK && copied < JOURNAL_SIZE) {
        ssize_t n = read(fd, bytes + copied, JOURNAL_SIZE - copied);
        if (n > 0) {
            copied += (size_t)n;
        } else if (n == 0) {
            status = XLINK_CORRUPT;
        } else if (errno != EINTR) {
            status = XLINK_IO;
        }
    }
    if (close(fd) != 0 && status == XLINK_OK) {
        status = XLINK_IO;
    }
    return status;
}

static bool in_slot(const xlink_linux_configuration_journal_t* j,
                    const xlink_fabric_configuration_record_t* r) {
    return xlink_fabric_valid_record(r) && r->participant == j->participant &&
           (r->phase == XLINK_FABRIC_JOURNAL_EMPTY ||
            r->id.authority == j->authority);
}

static xlink_status_t load(const xlink_linux_configuration_journal_t* j,
                           int dir, xlink_fabric_configuration_record_t* r) {
    uint8_t bytes[JOURNAL_SIZE];
    xlink_status_t status = load_bytes(dir, bytes);
    if (status != XLINK_OK) {
        return status;
    }
    uint8_t digest[DIGEST_SIZE];
    if (!checksum(bytes, digest)) {
        return XLINK_IO;
    }
    if (memcmp(bytes, magic, MAGIC_SIZE) ||
        memcmp(bytes + DIGEST_AT, digest, DIGEST_SIZE) || bytes[PHASE_AT + 1] ||
        bytes[PHASE_AT + 2] || bytes[PHASE_AT + 3]) {
        return XLINK_CORRUPT;
    }
    xlink_fabric_configuration_record_t loaded = {
        .participant = xlink_get32(bytes + PARTICIPANT_AT),
        .phase = bytes[PHASE_AT]};
    xlink_fabric_get_plan(bytes + PLAN_AT, &loaded.id);
    if (xlink_fabric_get64(bytes + AUTHORITY_AT) != j->authority ||
        !in_slot(j, &loaded)) {
        return XLINK_DENIED;
    }
    *r = loaded;
    return XLINK_OK;
}

static xlink_status_t clear_stage(int dir) {
    struct stat meta;
    if (fstatat(dir, staged_name, &meta, AT_SYMLINK_NOFOLLOW) != 0) {
        return errno == ENOENT ? XLINK_OK : XLINK_IO;
    }
    if (!private_file(&meta)) {
        return XLINK_DENIED;
    }
    return unlinkat(dir, staged_name, 0) == 0 ? XLINK_OK : XLINK_IO;
}

static bool write_bytes(int fd, const uint8_t bytes[JOURNAL_SIZE]) {
    if (fchmod(fd, 0600) != 0) {
        return false;
    }
    size_t copied = 0;
    while (copied < JOURNAL_SIZE) {
        ssize_t n = write(fd, bytes + copied, JOURNAL_SIZE - copied);
        if (n > 0) {
            copied += (size_t)n;
        } else if (n == 0 || errno != EINTR) {
            return false;
        }
    }
    return fsync(fd) == 0;
}

static xlink_status_t save(const xlink_linux_configuration_journal_t* j,
                           int dir,
                           const xlink_fabric_configuration_record_t* r,
                           bool fresh) {
    uint8_t bytes[JOURNAL_SIZE] = {0};
    memcpy(bytes, magic, MAGIC_SIZE);
    xlink_put32(bytes + PARTICIPANT_AT, r->participant);
    bytes[PHASE_AT] = r->phase;
    xlink_fabric_put64(bytes + AUTHORITY_AT, j->authority);
    xlink_fabric_put_plan(bytes + PLAN_AT, &r->id);
    if (!checksum(bytes, bytes + DIGEST_AT)) {
        return XLINK_IO;
    }
    xlink_status_t status = clear_stage(dir);
    if (status != XLINK_OK) {
        return status;
    }
    int fd = openat(dir, staged_name,
                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return XLINK_IO;
    }
    bool wrote = write_bytes(fd, bytes);
    int close_status = close(fd);
    if (!wrote || close_status != 0) {
        (void)unlinkat(dir, staged_name, 0);
        return XLINK_IO;
    }
    if (renameat2(dir, staged_name, dir, current_name,
                  fresh ? RENAME_NOREPLACE : 0) != 0) {
        status = fresh && errno == EEXIST ? XLINK_DUPLICATE : XLINK_IO;
        (void)unlinkat(dir, staged_name, 0);
        return status;
    }
    /* After a failed directory sync, do not undo a visible decision. A read
     * can confirm the durable record later, or restart can resolve it. */
    return fsync(dir) == 0 ? XLINK_OK : XLINK_IO;
}

static bool transition(const xlink_fabric_configuration_record_t* a,
                       const xlink_fabric_configuration_record_t* b) {
    uint8_t next = b->phase;
    if (!xlink_fabric_same_plan(&a->id, &b->id)) {
        return xlink_fabric_successor(a, &b->id) &&
               (b->participant ? (next == XLINK_FABRIC_JOURNAL_PREPARED ||
                                  next == XLINK_FABRIC_JOURNAL_ABORT)
                               : next == XLINK_FABRIC_JOURNAL_PROPOSED);
    }
    switch (a->phase) {
        case XLINK_FABRIC_JOURNAL_PROPOSED:
        case XLINK_FABRIC_JOURNAL_QUIESCED:
            return next == XLINK_FABRIC_JOURNAL_COMMITTED ||
                   next == XLINK_FABRIC_JOURNAL_ABORT;
        case XLINK_FABRIC_JOURNAL_PREPARED:
            return next == XLINK_FABRIC_JOURNAL_QUIESCED ||
                   next == XLINK_FABRIC_JOURNAL_ABORT;
        case XLINK_FABRIC_JOURNAL_COMMITTED:
            return next == XLINK_FABRIC_JOURNAL_COMPLETED;
        case XLINK_FABRIC_JOURNAL_ABORT:
            return next == XLINK_FABRIC_JOURNAL_ABORTED;
        default:
            return false;
    }
}

xlink_status_t xlink_linux_configuration_journal_provision(
    const xlink_linux_configuration_journal_t* j) {
    int dir;
    xlink_status_t status = lock(j, &dir);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_configuration_record_t r;
    status = load(j, dir, &r);
    if (status == XLINK_NOT_FOUND) {
        r = (xlink_fabric_configuration_record_t){.participant =
                                                      j->participant};
        status = save(j, dir, &r, true);
    } else if (status == XLINK_OK) {
        status = XLINK_DUPLICATE;
    }
    (void)close(dir);
    return status;
}

xlink_status_t xlink_linux_configuration_journal_read(
    void* context, xlink_fabric_configuration_record_t* record) {
    const xlink_linux_configuration_journal_t* j = context;
    if (!record) {
        return XLINK_INVALID;
    }
    int dir;
    xlink_status_t status = lock(j, &dir);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_configuration_record_t r;
    status = load(j, dir, &r);
    if (status == XLINK_OK) {
        status = fsync(dir) == 0 ? XLINK_OK : XLINK_IO;
    }
    (void)close(dir);
    if (status == XLINK_OK) {
        *record = r;
    }
    return status;
}

xlink_status_t xlink_linux_configuration_journal_compare_store(
    void* context, const xlink_fabric_configuration_record_t* expected,
    const xlink_fabric_configuration_record_t* next) {
    const xlink_linux_configuration_journal_t* j = context;
    if (!j || !expected || !next || !in_slot(j, expected) ||
        !in_slot(j, next) || !transition(expected, next)) {
        return XLINK_INVALID;
    }
    int dir;
    xlink_status_t status = lock(j, &dir);
    if (status != XLINK_OK) {
        return status;
    }
    xlink_fabric_configuration_record_t r;
    status = load(j, dir, &r);
    if (status == XLINK_OK) {
        status = r.phase == expected->phase &&
                         xlink_fabric_same_plan(&r.id, &expected->id)
                     ? save(j, dir, next, false)
                     : XLINK_DENIED;
    }
    (void)close(dir);
    return status;
}
