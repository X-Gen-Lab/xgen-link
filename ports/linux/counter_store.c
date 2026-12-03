/**
 * \file            counter_store.c
 * \brief           Linux durable exclusive nonce counter reservations
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <xlink/ports/linux/security.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    MAGIC_SIZE = 8,
    KEY_AT = MAGIC_SIZE,
    PREFIX_AT = KEY_AT + XLINK_SECURITY_KEY_ID_SIZE,
    BOUND_AT = PREFIX_AT + 4,
    DIGEST_AT = BOUND_AT + 8,
    DIGEST_SIZE = 32,
    RECORD_SIZE = DIGEST_AT + DIGEST_SIZE,
    NAME_SIZE = 64,
    STAGED_SIZE = NAME_SIZE + 5
};

static const uint8_t magic[MAGIC_SIZE] = {'X', 'L', 'I', 'N', 'K', 'N', '1', 0};

static bool name_for(char target[NAME_SIZE],
                     const uint8_t namespace_id[XLINK_SECURITY_KEY_ID_SIZE],
                     uint32_t prefix) {
    static const char hex[] = "0123456789abcdef";
    char key[2 * XLINK_SECURITY_KEY_ID_SIZE + 1];
    for (size_t i = 0; i < XLINK_SECURITY_KEY_ID_SIZE; ++i) {
        key[2 * i] = hex[namespace_id[i] >> 4U];
        key[2 * i + 1] = hex[namespace_id[i] & 15U];
    }
    key[sizeof(key) - 1] = '\0';
    const int n = snprintf(target, NAME_SIZE, "xlink-%s.%08" PRIx32 ".counter",
                           key, prefix);
    return n > 0 && n < NAME_SIZE;
}

static void put(uint8_t* dst, uint64_t value, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        dst[i] = (uint8_t)value;
        value >>= 8U;
    }
}

static uint64_t get(const uint8_t* src, size_t count) {
    uint64_t value = 0;
    while (count) {
        value = (value << 8U) | src[--count];
    }
    return value;
}

static bool digest(const uint8_t record[RECORD_SIZE],
                   uint8_t out[DIGEST_SIZE]) {
    size_t size;
    return EVP_Q_digest(NULL, "SHA256", NULL, record, DIGEST_AT, out, &size) ==
               1 &&
           size == DIGEST_SIZE;
}

static bool private_file(const struct stat* file) {
    return S_ISREG(file->st_mode) && file->st_uid == geteuid() &&
           file->st_nlink == 1 && (file->st_mode & 0077) == 0;
}

static xlink_status_t open_locked(int anchor, int* dir) {
    /* A fresh open description serializes threads that share the same anchor
     * and processes that inherited it. Advisory locks are for this filesystem
     * namespace, independently of untrusted association labels. */
    int fd =
        openat(anchor, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return XLINK_IO;
    }
    struct stat meta;
    xlink_status_t status = XLINK_IO;
    if (fstat(fd, &meta) == 0) {
        if (!S_ISDIR(meta.st_mode) || meta.st_uid != geteuid() ||
            (meta.st_mode & 0077) != 0) {
            status = XLINK_DENIED;
        } else {
            int rc;
            do {
                rc = flock(fd, LOCK_EX);
            } while (rc < 0 && errno == EINTR);
            if (rc == 0) {
                *dir = fd;
                return XLINK_OK;
            }
        }
    }
    (void)close(fd);
    return status;
}

static xlink_status_t
read_bound(int dir, const char* target,
           const uint8_t namespace_id[XLINK_SECURITY_KEY_ID_SIZE],
           uint32_t prefix, uint64_t* bound) {
    int fd =
        openat(dir, target, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return errno == ENOENT ? XLINK_NOT_FOUND
                               : (errno == ELOOP ? XLINK_DENIED : XLINK_IO);
    }

    uint8_t record[RECORD_SIZE], checksum[DIGEST_SIZE];
    struct stat meta;
    xlink_status_t status = XLINK_OK;
    if (fstat(fd, &meta) != 0) {
        status = XLINK_IO;
    } else if (!private_file(&meta) || (meta.st_mode & 0777) != 0600) {
        status = XLINK_DENIED;
    } else if (meta.st_size != RECORD_SIZE) {
        status = XLINK_CORRUPT;
    }

    size_t received = 0;
    while (status == XLINK_OK && received < sizeof(record)) {
        ssize_t n = read(fd, record + received, sizeof(record) - received);
        if (n > 0) {
            received += (size_t)n;
        } else if (n == 0) {
            status = XLINK_CORRUPT;
        } else if (errno != EINTR) {
            status = XLINK_IO;
        }
    }
    if (close(fd) != 0 && status == XLINK_OK) {
        status = XLINK_IO;
    }
    if (status != XLINK_OK) {
        return status;
    }
    if (!digest(record, checksum)) {
        return XLINK_IO;
    }
    if (memcmp(record, magic, sizeof(magic)) ||
        memcmp(record + KEY_AT, namespace_id, XLINK_SECURITY_KEY_ID_SIZE) ||
        get(record + PREFIX_AT, 4) != prefix ||
        memcmp(record + DIGEST_AT, checksum, sizeof(checksum))) {
        return XLINK_CORRUPT;
    }
    *bound = get(record + BOUND_AT, 8);
    return XLINK_OK;
}

static xlink_status_t clear_staged(int dir, const char* staged) {
    struct stat meta;
    if (fstatat(dir, staged, &meta, AT_SYMLINK_NOFOLLOW) != 0) {
        return errno == ENOENT ? XLINK_OK : XLINK_IO;
    }
    if (!private_file(&meta)) {
        return XLINK_DENIED;
    }
    /* A crash before rename can only leave an unconfirmed staging file.
     * No caller could have used counters from that file. */
    return unlinkat(dir, staged, 0) == 0 ? XLINK_OK : XLINK_IO;
}

static bool write_record(int fd, const uint8_t record[RECORD_SIZE]) {
    if (fchmod(fd, 0600) != 0) {
        return false;
    }
    size_t written = 0;
    while (written < RECORD_SIZE) {
        ssize_t n = write(fd, record + written, RECORD_SIZE - written);
        if (n > 0) {
            written += (size_t)n;
        } else if (n == 0 || errno != EINTR) {
            return false;
        }
    }
    return fsync(fd) == 0;
}

static xlink_status_t
commit(int dir, const char* target,
       const uint8_t namespace_id[XLINK_SECURITY_KEY_ID_SIZE], uint32_t prefix,
       uint64_t bound, bool fresh) {
    uint8_t record[RECORD_SIZE];
    memcpy(record, magic, sizeof(magic));
    memcpy(record + KEY_AT, namespace_id, XLINK_SECURITY_KEY_ID_SIZE);
    put(record + PREFIX_AT, prefix, 4);
    put(record + BOUND_AT, bound, 8);
    if (!digest(record, record + DIGEST_AT)) {
        return XLINK_IO;
    }

    char staged[STAGED_SIZE];
    int n = snprintf(staged, sizeof(staged), "%s.next", target);
    if (n <= 0 || (size_t)n >= sizeof(staged)) {
        return XLINK_INVALID;
    }
    xlink_status_t status = clear_staged(dir, staged);
    if (status != XLINK_OK) {
        return status;
    }
    int fd = openat(dir, staged,
                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return XLINK_IO;
    }
    bool synced = write_record(fd, record);
    int closed = close(fd);
    if (!synced || closed != 0) {
        (void)unlinkat(dir, staged, 0);
        return XLINK_IO;
    }
    if (renameat2(dir, staged, dir, target, fresh ? RENAME_NOREPLACE : 0) !=
        0) {
        status = fresh && errno == EEXIST ? XLINK_DUPLICATE : XLINK_IO;
        (void)unlinkat(dir, staged, 0);
        return status;
    }
    /* If this sync fails, the replacement must remain. The next call starts at
     * whichever upper bound is visible after recovery, and this call gives the
     * caller no range. Rolling back here could reuse a previously issued bound.
     */
    return fsync(dir) == 0 ? XLINK_OK : XLINK_IO;
}

xlink_status_t xlink_linux_counter_provision(
    int directory_fd, const uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE],
    uint32_t prefix, uint64_t initial_bound) {
    char target[NAME_SIZE];
    if (directory_fd < 0 || !key_namespace ||
        !name_for(target, key_namespace, prefix)) {
        return XLINK_INVALID;
    }
    int dir;
    xlink_status_t status = open_locked(directory_fd, &dir);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t current;
    status = read_bound(dir, target, key_namespace, prefix, &current);
    if (status == XLINK_NOT_FOUND) {
        status =
            commit(dir, target, key_namespace, prefix, initial_bound, true);
    } else if (status == XLINK_OK) {
        status = XLINK_DUPLICATE;
    }
    (void)close(dir);
    return status;
}

xlink_status_t xlink_linux_counter_reserve(
    void* context, const uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE],
    uint32_t prefix, uint32_t count, uint64_t* first) {
    const int* directory_fd = context;
    char target[NAME_SIZE];
    if (!directory_fd || *directory_fd < 0 || !key_namespace || !count ||
        !first || !name_for(target, key_namespace, prefix)) {
        return XLINK_INVALID;
    }
    int dir;
    xlink_status_t status = open_locked(*directory_fd, &dir);
    if (status != XLINK_OK) {
        return status;
    }
    uint64_t current;
    status = read_bound(dir, target, key_namespace, prefix, &current);
    if (status == XLINK_OK) {
        if (count > UINT64_MAX - current) {
            status = XLINK_EXHAUSTED;
        } else {
            status = commit(dir, target, key_namespace, prefix, current + count,
                            false);
        }
    }
    (void)close(dir);
    if (status == XLINK_OK) {
        *first = current;
    }
    return status;
}
