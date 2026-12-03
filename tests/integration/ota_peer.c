/**
 * \file            ota_peer.c
 * \brief           Rebootable loopback OTA endpoint with a durable staging slot
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#define _POSIX_C_SOURCE 200809L

#include <xlink/executor.h>
#include <xlink/posix.h>
#include <xlink/services.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define OTA_MTU 256U

typedef struct {
    int directory;
    uint32_t staging;
    uint32_t selected;
    uint8_t public_key[32];
    const char* pause_operation;
    const char* pause_boundary;
} storage_t;

/* Only the fixture's owner stops here. The test can SIGKILL that process or
 * send a newline to let this one callback finish normally. */
static void pause_at(storage_t* storage, const char* operation,
                     const char* boundary) {
    if (storage->pause_operation == NULL ||
        strcmp(storage->pause_operation, operation) != 0 ||
        strcmp(storage->pause_boundary, boundary) != 0) {
        return;
    }
    printf("PAUSED %s %s\n", operation, boundary);
    fflush(stdout);
    if (getchar() != '\n') {
        _exit(EXIT_FAILURE);
    }
    storage->pause_operation = NULL;
}

/* The fixture owns its on-disk checkpoint format independently of C layouts. */
static uint32_t get_u32(const uint8_t* p) {
    return p[0] | (uint32_t)p[1] << 8U | (uint32_t)p[2] << 16U |
           (uint32_t)p[3] << 24U;
}

static void put_u32(uint8_t* p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(value >> (8U * i));
    }
}

static xlink_status_t read_at(int fd, uint8_t* bytes, size_t size,
                              off_t offset) {
    while (size != 0U) {
        ssize_t count = pread(fd, bytes, size, offset);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return XLINK_IO;
        }
        bytes += (size_t)count;
        size -= (size_t)count;
        offset += count;
    }
    return XLINK_OK;
}

static xlink_status_t write_at(int fd, const uint8_t* bytes, size_t size,
                               off_t offset) {
    while (size != 0U) {
        ssize_t count = pwrite(fd, bytes, size, offset);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return XLINK_IO;
        }
        bytes += (size_t)count;
        size -= (size_t)count;
        offset += count;
    }
    return fsync(fd) == 0 ? XLINK_OK : XLINK_IO;
}

static xlink_status_t load_checkpoint(void* context,
                                      xlink_update_state_t* state) {
    storage_t* storage = context;
    int fd = openat(storage->directory, "checkpoint", O_RDONLY);
    if (fd < 0) {
        if (errno != ENOENT) {
            return XLINK_IO;
        }
        *state = (xlink_update_state_t){0};
        storage->selected = 0U;
        return XLINK_OK;
    }
    uint8_t raw[17];
    xlink_status_t err = read_at(fd, raw, sizeof(raw), 0);
    close(fd);
    if (err == XLINK_OK) {
        *state = (xlink_update_state_t){.phase = raw[0],
                                        .id = get_u32(raw + 1),
                                        .total = get_u32(raw + 5),
                                        .committed = get_u32(raw + 9)};
        storage->staging = state->id;
        storage->selected = get_u32(raw + 13);
    }
    return err;
}

static xlink_status_t save_checkpoint(void* context,
                                      const xlink_update_state_t* state) {
    storage_t* storage = context;
    const char* operation;
    switch (state->phase) {
        case XLINK_UPDATE_WRITING:
            operation = state->committed == 0U ? "begin" : "write";
            break;
        case XLINK_UPDATE_VERIFIED:
            operation = "finish";
            break;
        case XLINK_UPDATE_SELECTED:
            operation = "activate";
            break;
        case XLINK_UPDATE_ABORTED:
            operation = "abort";
            break;
        default:
            return XLINK_INVALID;
    }
    uint8_t raw[17] = {state->phase};
    put_u32(raw + 1, state->id);
    put_u32(raw + 5, state->total);
    put_u32(raw + 9, state->committed);
    put_u32(raw + 13, state->phase == XLINK_UPDATE_SELECTED
                          ? state->id
                          : storage->selected);
    int fd =
        openat(storage->directory, ".new", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return XLINK_IO;
    }
    xlink_status_t err = write_at(fd, raw, sizeof(raw), 0);
    if (close(fd) != 0 || err != XLINK_OK) {
        return XLINK_IO;
    }
    pause_at(storage, operation, "before");
    if (renameat(storage->directory, ".new", storage->directory,
                 "checkpoint") != 0 ||
        fsync(storage->directory) != 0) {
        return XLINK_IO;
    }
    pause_at(storage, operation, "after");
    return XLINK_OK;
}

static int open_image(storage_t* storage, uint32_t id, int flags) {
    char name[32];
    int n = snprintf(name, sizeof(name), "image-%" PRIu32 ".bin", id);
    if (n <= 0 || (size_t)n >= sizeof(name)) {
        return -1;
    }
    return openat(storage->directory, name, flags, 0600);
}

static xlink_status_t prepare_image(void* context, uint32_t id,
                                    uint32_t total) {
    (void)total;
    storage_t* storage = context;
    if (storage->selected == id) {
        return XLINK_DENIED;
    }
    int fd = open_image(storage, id, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        return XLINK_IO;
    }
    pause_at(storage, "begin", "work");
    bool saved = fsync(fd) == 0;
    if (close(fd) != 0 || !saved || fsync(storage->directory) != 0) {
        return XLINK_IO;
    }
    return XLINK_OK;
}

static xlink_status_t write_image(void* context, uint32_t offset,
                                  const uint8_t* data, size_t size) {
    storage_t* storage = context;
    int fd = open_image(storage, storage->staging, O_WRONLY);
    if (fd < 0) {
        return XLINK_IO;
    }
    pause_at(storage, "write", "work");
    xlink_status_t err = write_at(fd, data, size, offset);
    return close(fd) == 0 ? err : XLINK_IO;
}

static xlink_status_t read_image(void* context, uint32_t offset, uint8_t* data,
                                 size_t size) {
    storage_t* storage = context;
    int fd = open_image(storage, storage->staging, O_RDONLY);
    if (fd < 0) {
        return XLINK_IO;
    }
    xlink_status_t err = read_at(fd, data, size, offset);
    close(fd);
    return err;
}

static xlink_status_t verify_image(void* context, uint32_t id, uint32_t size) {
    storage_t* storage = context;
    if (id != storage->staging) {
        return XLINK_INVALID;
    }
    pause_at(storage, "finish", "work");
    return xlink_image_verify_ed25519(read_image, context, size,
                                      storage->public_key, 0x1234U, 7U);
}

static bool authorize(void* context, const xlink_msg_t* msg) {
    (void)context;
    /* This test admits only its single, connected loopback management peer. */
    return msg->source == 1;
}

static xlink_status_t ingress(void* context, uint32_t neighbor,
                              const uint8_t* packet, size_t size) {
    return xlink_runtime_ingress(context, 0U, neighbor, packet, size);
}

static bool hex_key(const char* text, uint8_t* key) {
    if (strlen(text) != 64) {
        return false;
    }
    for (size_t i = 0; i < 32; ++i) {
        char pair[3] = {text[2 * i], text[2 * i + 1], 0};
        char* end;
        long value = strtol(pair, &end, 16);
        if (*end != 0 || value < 0) {
            return false;
        }
        key[i] = (uint8_t)value;
    }
    return true;
}

static int connect_client(void) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t length = sizeof(address);
    if (fd < 0 || bind(fd, (struct sockaddr*)&address, length) < 0 ||
        getsockname(fd, (struct sockaddr*)&address, &length) < 0) {
        if (fd >= 0) {
            close(fd);
        }
        return -1;
    }
    printf("READY %u\n", (unsigned)ntohs(address.sin_port));
    fflush(stdout);
    /* Peek preserves the first request for the production POSIX binding. */
    uint8_t byte;
    if (recvfrom(fd, &byte, 1, MSG_PEEK, (struct sockaddr*)&address, &length) <=
            0 ||
        address.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
        connect(fd, (struct sockaddr*)&address, length) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int serve(storage_t* storage, int fd, uint32_t incarnation) {
    uint8_t rx[OTA_MTU], tx[OTA_MTU];
    xlink_posix_t io;
    if (xlink_posix_init(&io, fd, XLINK_POSIX_DATAGRAM, 1, OTA_MTU, rx,
                         sizeof(rx), tx, sizeof(tx)) != XLINK_OK) {
        return 1;
    }
    const xlink_route_t route = {
        .first = 1, .last = 1, .interface_id = 0, .next_hop = 1};
    const xlink_interface_t port = {.id = 0,
                                    .max_packet = OTA_MTU,
                                    .transmit = xlink_posix_send,
                                    .context = &io};
    const xlink_queue_class_t queue = {.packet_size = OTA_MTU, .count = 8};
    const xlink_runtime_config_t network = {.node_capacity = 1,
                                            .interfaces = &port,
                                            .interface_count = 1,
                                            .routes = &route,
                                            .route_count = 1,
                                            .queues = &queue,
                                            .queue_class_count = 1,
                                            .reserved_feedback = 1};
    const xlink_update_ops_t ops = {.load = load_checkpoint,
                                    .save = save_checkpoint,
                                    .prepare = prepare_image,
                                    .write = write_image,
                                    .read = read_image,
                                    .verify = verify_image,
                                    .select = save_checkpoint};
    xlink_update_t update = {
        .ops = &ops, .context = storage, .capacity = 1024U * 1024U};
    xlink_device_info_t info = {.device_uid = {0x32},
                                .instance_id = 1,
                                .max_payload = 96,
                                .max_transactions = 1,
                                .capabilities = XLINK_CAP_OTA | XLINK_CAP_RPC,
                                .roles = XLINK_ROLE_LEAF,
                                .protocol_major = 1};
    xlink_services_t services = {
        .info = &info, .update = &update, .authorize = authorize};
    size_t bytes, alignment;
    if (xlink_runtime_requirements(&network, &bytes, &alignment) != XLINK_OK) {
        return 1;
    }
    void* nw = malloc(bytes);
    xlink_runtime_t* runtime;
    if (nw == NULL ||
        xlink_runtime_init(&network, nw, bytes, &runtime) != XLINK_OK) {
        free(nw);
        return 1;
    }
    xlink_messaging_config_t config = {.node = 2,
                                       .session = incarnation,
                                       .emit_context = runtime,
                                       .emit = xlink_messaging_emit_runtime,
                                       .default_service =
                                           xlink_services_dispatch,
                                       .default_service_context = &services,
                                       .max_payload = 96,
                                       .max_reply = 64,
                                       .history_count = 64,
                                       .history_ms = 30000,
                                       .peer_count = 1};
    void* mw = NULL;
    xlink_messenger_t* messenger = NULL;
    int result = 1;
    if (xlink_messaging_requirements(&config, &bytes, &alignment) != XLINK_OK ||
        (mw = malloc(bytes)) == NULL ||
        xlink_messaging_init(&config, mw, bytes, &messenger) != XLINK_OK) {
        goto done;
    }
    const xlink_node_config_t node = {.id = config.node,
                                      .session = config.session,
                                      .receive = xlink_messaging_receive,
                                      .context = messenger};
    xlink_executor_t exec;
    if (xlink_runtime_add_node(runtime, &node) != XLINK_OK ||
        xlink_executor_init(&exec, runtime, &messenger, 1) != XLINK_OK) {
        goto done;
    }
    struct pollfd wait = {.fd = fd, .events = POLLIN};
    for (;;) {
        if (poll(&wait, 1, 10) < 0 && errno != EINTR) {
            break;
        }
        struct timespec time;
        if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
            break;
        }
        uint32_t now = (uint32_t)time.tv_sec * UINT32_C(1000) +
                       (uint32_t)(time.tv_nsec / 1000000L);
        size_t attempts;
        xlink_status_t err = xlink_posix_read(&io, OTA_MTU, ingress, runtime);
        if (err != XLINK_OK && err != XLINK_BUSY) {
            break;
        }
        err = xlink_executor_step(&exec, now, 16, &attempts);
        if (err != XLINK_OK && err != XLINK_BUSY) {
            break;
        }
        err = xlink_posix_flush(&io);
        if (err != XLINK_OK && err != XLINK_BUSY) {
            break;
        }
    }
done:
    xlink_runtime_destroy(runtime);
    if (messenger != NULL) {
        xlink_messaging_destroy(messenger);
    }
    free(nw);
    free(mw);
    return result;
}

int main(int argc, char** argv) {
    storage_t storage = {0};
    if ((argc != 4 && argc != 6) || !hex_key(argv[2], storage.public_key)) {
        return 2;
    }
    if (argc == 6) {
        storage.pause_operation = argv[4];
        storage.pause_boundary = argv[5];
    }
    char* end;
    errno = 0;
    unsigned long incarnation = strtoul(argv[3], &end, 10);
    if (*end != 0 || errno != 0 || incarnation == 0UL ||
        incarnation > UINT32_MAX) {
        return 2;
    }
    storage.directory = open(argv[1], O_RDONLY);
    if (storage.directory < 0) {
        return 1;
    }
    int fd = connect_client();
    int result = fd >= 0 ? serve(&storage, fd, (uint32_t)incarnation) : 1;
    if (fd >= 0) {
        close(fd);
    }
    close(storage.directory);
    return result;
}
