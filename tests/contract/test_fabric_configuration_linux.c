/**
 * \file            test_fabric_configuration_linux.c
 * \brief           Check Fabric journal persistence and failed-write recovery
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#define _GNU_SOURCE
#include <xlink/ports/linux/fabric_configuration.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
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
static enum { SYNC_OK, FILE_FAIL, DIR_FAIL } fail_sync;

int __real_fsync(int fd);

int __wrap_fsync(int fd) {
    struct stat meta;
    if (fail_sync != SYNC_OK && fstat(fd, &meta) == 0 &&
        (S_ISDIR(meta.st_mode) ? fail_sync == DIR_FAIL
                               : fail_sync == FILE_FAIL)) {
        fail_sync = SYNC_OK;
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}
#endif

static const char journal_file[] = "xlink-configuration.journal";
static const char staged_file[] = "xlink-configuration.journal.next";
static const xlink_fabric_plan_id_t proposal = {.transaction = 23,
                                                .base_revision = 19,
                                                .target_revision = 20,
                                                .authority = 319,
                                                .digest = {0x9a, 0xc3, 0x02}};

static bool child_ok(pid_t child) {
    int status;
    return child > 0 && waitpid(child, &status, 0) == child &&
           WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int persistence(xlink_linux_configuration_journal_t* slot) {
    xlink_fabric_configuration_record_t found = {.phase = 99};
    CHECK(xlink_linux_configuration_journal_read(slot, &found) ==
              XLINK_NOT_FOUND &&
          found.phase == 99);
    CHECK(xlink_linux_configuration_journal_provision(slot) == XLINK_OK);
    CHECK(xlink_linux_configuration_journal_provision(slot) == XLINK_DUPLICATE);
    CHECK(xlink_linux_configuration_journal_read(slot, &found) == XLINK_OK &&
          found.phase == XLINK_FABRIC_JOURNAL_EMPTY);
    xlink_linux_configuration_journal_t wrong_scope = *slot;
    ++wrong_scope.authority;
    CHECK(xlink_linux_configuration_journal_read(&wrong_scope, &found) ==
          XLINK_DENIED);
    wrong_scope = *slot;
    ++wrong_scope.participant;
    CHECK(xlink_linux_configuration_journal_read(&wrong_scope, &found) ==
          XLINK_DENIED);

    xlink_fabric_configuration_record_t proposed = {
        .id = proposal, .phase = XLINK_FABRIC_JOURNAL_PROPOSED};
    pid_t child = fork();
    if (child == 0) {
        _exit(xlink_linux_configuration_journal_compare_store(
                  slot, &found, &proposed) == XLINK_OK
                  ? 0
                  : 1);
    }
    CHECK(child_ok(child));
    CHECK(xlink_linux_configuration_journal_read(slot, &found) == XLINK_OK &&
          found.phase == XLINK_FABRIC_JOURNAL_PROPOSED &&
          found.id.transaction == proposal.transaction &&
          found.id.digest[0] == proposal.digest[0]);
    xlink_fabric_configuration_record_t committed = proposed;
    committed.phase = XLINK_FABRIC_JOURNAL_COMMITTED;

    int exclusion = openat(slot->directory_fd, ".", O_RDONLY | O_DIRECTORY);
    CHECK(exclusion >= 0 && flock(exclusion, LOCK_EX | LOCK_NB) == 0);
    child = fork();
    if (child == 0) {
        _exit(xlink_linux_configuration_journal_compare_store(
                  slot, &proposed, &committed) == XLINK_BUSY
                  ? 0
                  : 1);
    }
    CHECK(child_ok(child) && close(exclusion) == 0);

    xlink_fabric_configuration_record_t other = proposed;
    ++other.id.transaction;
    xlink_fabric_configuration_record_t other_commit = other;
    other_commit.phase = XLINK_FABRIC_JOURNAL_COMMITTED;
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &other, &other_commit) == XLINK_DENIED);
#ifdef XLINK_TEST_WRAP_FSYNC
    fail_sync = FILE_FAIL;
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &proposed, &committed) == XLINK_IO);
    CHECK(xlink_linux_configuration_journal_read(slot, &found) == XLINK_OK &&
          found.phase == XLINK_FABRIC_JOURNAL_PROPOSED);
    fail_sync = DIR_FAIL;
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &proposed, &committed) == XLINK_IO);
    fail_sync = DIR_FAIL;
    CHECK(xlink_linux_configuration_journal_read(slot, &found) == XLINK_IO &&
          found.phase == XLINK_FABRIC_JOURNAL_PROPOSED);
#else
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &proposed, &committed) == XLINK_OK);
#endif
    CHECK(xlink_linux_configuration_journal_read(slot, &found) == XLINK_OK &&
          found.phase == XLINK_FABRIC_JOURNAL_COMMITTED);
    xlink_fabric_configuration_record_t cancelled = committed;
    cancelled.phase = XLINK_FABRIC_JOURNAL_ABORT;
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &committed, &cancelled) == XLINK_INVALID);
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &proposed, &committed) == XLINK_DENIED);
    xlink_fabric_configuration_record_t finished = committed;
    finished.phase = XLINK_FABRIC_JOURNAL_COMPLETED;
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &committed, &finished) == XLINK_OK);
    CHECK(xlink_linux_configuration_journal_read(slot, &found) == XLINK_OK &&
          found.phase == XLINK_FABRIC_JOURNAL_COMPLETED);
    ++other.id.target_revision;
    CHECK(xlink_linux_configuration_journal_compare_store(
              slot, &finished, &other) == XLINK_INVALID);
    other.id.base_revision = proposal.target_revision;
    CHECK(xlink_linux_configuration_journal_compare_store(slot, &finished,
                                                          &other) == XLINK_OK);

    int fd = openat(slot->directory_fd, journal_file, O_WRONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    CHECK(ftruncate(fd, 18) == 0 && close(fd) == 0);
    CHECK(xlink_linux_configuration_journal_read(slot, &found) ==
              XLINK_CORRUPT &&
          found.phase == XLINK_FABRIC_JOURNAL_COMPLETED);
    CHECK(xlink_linux_configuration_journal_provision(slot) == XLINK_CORRUPT);
    return 0;
}

int main(void) {
    char path[] = "/tmp/xlink-configuration-XXXXXX";
    CHECK(mkdtemp(path));
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    CHECK(dir >= 0);
    xlink_linux_configuration_journal_t slot = {
        .directory_fd = dir, .authority = proposal.authority};
    int result = persistence(&slot);
    (void)unlinkat(dir, journal_file, 0);
    (void)unlinkat(dir, staged_file, 0);
    (void)close(dir);
    (void)rmdir(path);
    return result;
}
