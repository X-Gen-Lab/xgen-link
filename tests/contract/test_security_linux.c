/**
 * \file            test_security_linux.c
 * \brief           Verify EVP AEAD and crash-safe Linux counter leases
 * \author          X-Gen Lab
 * \version         2.3.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <xlink/ports/linux/security.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

#ifdef XLINK_TEST_WRAP_FSYNC
static bool fail_directory_sync;
int __real_fsync(int fd);
int __wrap_fsync(int fd);

int __wrap_fsync(int fd) {
    struct stat file;
    if (fail_directory_sync && fstat(fd, &file) == 0 && S_ISDIR(file.st_mode)) {
        fail_directory_sync = false;
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}
#endif

/* RFC 8439 section 2.8.2 known answer. */
static const uint8_t key[] = {0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
                              0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
                              0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
                              0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f};
static const uint8_t nonce[] = {0x07, 0x00, 0x00, 0x00, 0x40, 0x41,
                                0x42, 0x43, 0x44, 0x45, 0x46, 0x47};
static const uint8_t aad[] = {0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1,
                              0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7};
static const uint8_t ciphertext[] = {
    0xd3, 0x1a, 0x8d, 0x34, 0x64, 0x8e, 0x60, 0xdb, 0x7b, 0x86, 0xaf, 0xbc,
    0x53, 0xef, 0x7e, 0xc2, 0xa4, 0xad, 0xed, 0x51, 0x29, 0x6e, 0x08, 0xfe,
    0xa9, 0xe2, 0xb5, 0xa7, 0x36, 0xee, 0x62, 0xd6, 0x3d, 0xbe, 0xa4, 0x5e,
    0x8c, 0xa9, 0x67, 0x12, 0x82, 0xfa, 0xfb, 0x69, 0xda, 0x92, 0x72, 0x8b,
    0x1a, 0x71, 0xde, 0x0a, 0x9e, 0x06, 0x0b, 0x29, 0x05, 0xd6, 0xa5, 0xb6,
    0x7e, 0xcd, 0x3b, 0x36, 0x92, 0xdd, 0xbd, 0x7f, 0x2d, 0x77, 0x8b, 0x8c,
    0x98, 0x03, 0xae, 0xe3, 0x28, 0x09, 0x1b, 0x58, 0xfa, 0xb3, 0x24, 0xe4,
    0xfa, 0xd6, 0x75, 0x94, 0x55, 0x85, 0x80, 0x8b, 0x48, 0x31, 0xd7, 0xbc,
    0x3f, 0xf4, 0xde, 0xf0, 0x8e, 0x4b, 0x7a, 0x9d, 0xe5, 0x76, 0xd2, 0x65,
    0x86, 0xce, 0xc6, 0x4b, 0x61, 0x16};
static const uint8_t tag[] = {0x1a, 0xe1, 0x0b, 0x59, 0x4f, 0x09, 0xe2, 0x6a,
                              0x7e, 0x90, 0x2e, 0xcb, 0xd0, 0x60, 0x06, 0x91};
static const uint8_t plaintext[] =
    "Ladies and Gentlemen of the class of '99: If I could offer you only one "
    "tip for the future, sunscreen would be it.";

static int crypto(uint8_t namespace_id[XLINK_SECURITY_KEY_ID_SIZE]) {
    xlink_linux_aead_t aead = {0}, alias = {0};
    uint8_t other[XLINK_SECURITY_KEY_ID_SIZE];
    CHECK(xlink_linux_aead_init(&aead, key, namespace_id) == XLINK_OK);
    CHECK(xlink_linux_aead_init(&aead, key, other) == XLINK_BUSY);
    CHECK(xlink_linux_aead_init(&alias, key, other) == XLINK_OK);
    CHECK(memcmp(namespace_id, other, sizeof(other)) == 0);
    CHECK(memcmp(namespace_id, xlink_linux_aead_ops.key_namespace(&aead),
                 sizeof(other)) == 0);
    xlink_linux_aead_close(&alias);
    CHECK(xlink_linux_aead_ops.key_namespace(&alias) == NULL);

    uint8_t body[sizeof(ciphertext)], generated_tag[sizeof(tag)];
    memcpy(body, plaintext, sizeof(body));
    CHECK(xlink_linux_aead_ops.seal(&aead, nonce, aad, 4, aad + 4,
                                    sizeof(aad) - 4, body, sizeof(body), body,
                                    generated_tag) == XLINK_OK);
    CHECK(memcmp(body, ciphertext, sizeof(body)) == 0);
    CHECK(memcmp(generated_tag, tag, sizeof(tag)) == 0);

    generated_tag[0] ^= 1U;
    CHECK(xlink_linux_aead_ops.open(&aead, nonce, aad, sizeof(aad), NULL, 0,
                                    body, sizeof(body), body,
                                    generated_tag) == XLINK_DENIED);
    const uint8_t zero[sizeof(body)] = {0};
    CHECK(memcmp(body, zero, sizeof(body)) == 0);
    CHECK(xlink_linux_aead_ops.open(&aead, nonce, aad, sizeof(aad), NULL, 0,
                                    ciphertext, sizeof(ciphertext), body,
                                    tag) == XLINK_OK);
    CHECK(memcmp(body, plaintext, sizeof(body)) == 0);
    xlink_linux_aead_close(&aead);
    CHECK(xlink_linux_aead_ops.open(&aead, nonce, aad, sizeof(aad), NULL, 0,
                                    ciphertext, sizeof(ciphertext), body,
                                    tag) == XLINK_INVALID);
    return 0;
}

static int record_name(int dir, char* name, size_t capacity) {
    int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(fd >= 0);
    DIR* reader = fdopendir(fd);
    if (!reader) {
        (void)close(fd);
        return 1;
    }
    bool found = false;
    struct dirent* entry;
    while ((entry = readdir(reader))) {
        const char* filename = entry->d_name;
        if (!strcmp(filename, ".") || !strcmp(filename, "..")) {
            continue;
        }
        size_t size = strlen(filename) + 1;
        if (size > capacity || found) {
            (void)closedir(reader);
            return 1;
        }
        memcpy(name, filename, size);
        found = true;
    }
    return closedir(reader) == 0 && found ? 0 : 1;
}

static int interrupted_and_concurrent(int dir, const uint8_t* key_id,
                                      uint32_t prefix) {
    uint32_t count = 8;
    pid_t reset = fork();
    CHECK(reset >= 0);
    if (!reset) {
        uint64_t first;
        /* Exit with the interval still leased. A later issuer cannot know
         * which counters the previous process used. */
        _exit(xlink_linux_counter_reserve(&dir, key_id, prefix, count,
                                          &first) == XLINK_OK &&
                      first == 0
                  ? 0
                  : 1);
    }
    int result;
    CHECK(waitpid(reset, &result, 0) == reset && WIFEXITED(result) &&
          WEXITSTATUS(result) == 0);

    enum { WORKERS = 4 };

    int replies[2];
    CHECK(pipe(replies) == 0);
    pid_t children[WORKERS];
    for (unsigned i = 0; i < WORKERS; ++i) {
        pid_t child = fork();
        CHECK(child >= 0);
        if (!child) {
            (void)close(replies[0]);
            uint64_t first;
            xlink_status_t status = xlink_linux_counter_reserve(
                &dir, key_id, prefix, count, &first);
            bool written = status == XLINK_OK &&
                           write(replies[1], &first, sizeof(first)) ==
                               (ssize_t)sizeof(first);
            _exit(written ? 0 : 1);
        }
        children[i] = child;
    }
    CHECK(close(replies[1]) == 0);
    bool seen[WORKERS] = {0};
    for (unsigned i = 0; i < WORKERS; ++i) {
        uint64_t bound;
        CHECK(read(replies[0], &bound, sizeof(bound)) ==
              (ssize_t)sizeof(bound));
        CHECK(bound >= count && bound <= WORKERS * count && bound % count == 0);
        size_t index = (size_t)(bound / count - 1);
        CHECK(!seen[index]);
        seen[index] = true;
    }
    CHECK(close(replies[0]) == 0);
    for (unsigned i = 0; i < WORKERS; ++i) {
        CHECK(waitpid(children[i], &result, 0) == children[i] &&
              WIFEXITED(result) && WEXITSTATUS(result) == 0);
    }
    uint64_t first = UINT64_MAX;
    CHECK(xlink_linux_counter_reserve(&dir, key_id, prefix, 1, &first) ==
              XLINK_OK &&
          first == (WORKERS + 1) * count);
    return 0;
}

static int durability(const uint8_t namespace_id[XLINK_SECURITY_KEY_ID_SIZE]) {
    char directory[] = "/tmp/xlink-counter-XXXXXX";
    CHECK(mkdtemp(directory) != NULL);
    int dir = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(dir >= 0);

    uint64_t first = 999;
    const uint32_t prefix = 0xf10203d4U;
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix, 8, &first) ==
              XLINK_NOT_FOUND &&
          first == 999);
    CHECK(xlink_linux_counter_provision(dir, namespace_id, prefix, 0) ==
          XLINK_OK);
    CHECK(xlink_linux_counter_provision(dir, namespace_id, prefix, 3) ==
          XLINK_DUPLICATE);
    CHECK(interrupted_and_concurrent(dir, namespace_id, prefix) == 0);

    char entry[80], stage[86], renamed[87];
    CHECK(record_name(dir, entry, sizeof(entry)) == 0);
    CHECK(snprintf(stage, sizeof(stage), "%s.next", entry) > 0);
    CHECK(snprintf(renamed, sizeof(renamed), "%s.backup", entry) > 0);

    /* An interrupted writer can leave only its private staging file. */
    int fd = openat(dir, stage, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    CHECK(fd >= 0);
    CHECK(write(fd, "partial", 7) == 7 && close(fd) == 0);
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix, 2, &first) ==
              XLINK_OK &&
          first == 41);

#ifdef XLINK_TEST_WRAP_FSYNC
    /* The new bound is visible after rename, but sync failure means the
     * caller must not issue a counter. Recovery skips the exposed range. */
    first = 999;
    fail_directory_sync = true;
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix, 2, &first) ==
              XLINK_IO &&
          first == 999 && !fail_directory_sync);
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix, 1, &first) ==
              XLINK_OK &&
          first == 45);
#endif

    CHECK(renameat(dir, entry, dir, renamed) == 0);
    CHECK(symlinkat(renamed, dir, entry) == 0);
    first = 999;
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix, 2, &first) ==
              XLINK_DENIED &&
          first == 999);
    CHECK(unlinkat(dir, entry, 0) == 0);
    CHECK(renameat(dir, renamed, dir, entry) == 0);

    fd = openat(dir, entry, O_WRONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    CHECK(write(fd, "bad", 3) == 3 && close(fd) == 0);
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix, 2, &first) ==
              XLINK_CORRUPT &&
          first == 999);
    CHECK(xlink_linux_counter_provision(dir, namespace_id, prefix, 0) ==
          XLINK_CORRUPT);
    CHECK(unlinkat(dir, entry, 0) == 0);

    CHECK(xlink_linux_counter_provision(dir, namespace_id, prefix + 1,
                                        UINT64_MAX - 1) == XLINK_OK);
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix + 1, 2,
                                      &first) == XLINK_EXHAUSTED &&
          first == 999);
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix + 1, 1,
                                      &first) == XLINK_OK &&
          first == UINT64_MAX - 1);
    CHECK(xlink_linux_counter_reserve(&dir, namespace_id, prefix + 1, 1,
                                      &first) == XLINK_EXHAUSTED &&
          first == UINT64_MAX - 1);

    CHECK(record_name(dir, entry, sizeof(entry)) == 0);
    CHECK(unlinkat(dir, entry, 0) == 0);
    CHECK(close(dir) == 0 && rmdir(directory) == 0);
    return 0;
}

int main(void) {
    uint8_t key_namespace[XLINK_SECURITY_KEY_ID_SIZE];
    CHECK(crypto(key_namespace) == 0);
    CHECK(durability(key_namespace) == 0);
    return 0;
}
