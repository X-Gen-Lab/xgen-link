/**
 * \file            test_services.c
 * \brief           Standard services through the public dispatch and event
 * ports \author          X-Gen Lab \version         1.0.0 \date 2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xlink/services.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);         \
            exit(EXIT_FAILURE);                                                \
        }                                                                      \
    } while (0)

static bool allow(void* ctx, const xlink_msg_t* msg) {
    (void)ctx;
    return msg->source == 1U;
}

static xlink_status_t call(xlink_services_t* services, uint16_t source,
                           uint16_t port, const uint8_t* body, uint16_t size,
                           uint8_t* reply, size_t capacity, size_t* length) {
    xlink_msg_t message = {.source = source,
                           .destination = 2,
                           .type = XLINK_REQUEST,
                           .session = 1,
                           .port = port,
                           .payload = body,
                           .payload_len = size};
    return xlink_services_dispatch(services, &message, reply, capacity, length);
}

static void test_parameter(void) {
    int32_t value = -3;
    xlink_parameter_t params[] = {{.id = 4,
                                   .value = &value,
                                   .minimum = -10,
                                   .maximum = 10,
                                   .writable = true}};
    xlink_services_t services = {
        .parameters = params, .parameter_count = 1, .authorize = allow};
    uint8_t set[] = {4, 0, 5, 0, 0, 0};
    uint8_t reply[64];
    size_t length;
    CHECK(call(&services, 2, XLINK_PORT_PARAMETER_SET, set, sizeof(set), reply,
               sizeof(reply), &length) == XLINK_DENIED);
    CHECK(value == -3);
    CHECK(call(&services, 1, XLINK_PORT_PARAMETER_SET, set, sizeof(set), reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(value == 5 && length == 0U);
    CHECK(call(&services, 1, XLINK_PORT_PARAMETER_GET, set, 2, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(length == 4U && reply[0] == 5U);
    set[2] = 150;
    CHECK(call(&services, 1, XLINK_PORT_PARAMETER_SET, set, sizeof(set), reply,
               sizeof(reply), &length) == XLINK_INVALID);
    CHECK(value == 5);
}

static uint32_t get_clock(void* context) {
    uint32_t* ticks = context;
    return (*ticks)++;
}

static void test_clock_log(void) {
    int32_t offset;
    uint32_t delay;
    CHECK(xlink_clock_estimate(UINT32_MAX - 4, 102, 105, 10, &offset, &delay) ==
          XLINK_OK);
    CHECK(offset == 101 && delay == 12U);
    CHECK(xlink_clock_estimate(1, 2, 90, 4, &offset, &delay) == XLINK_INVALID);
    uint8_t bytes[16];
    xlink_log_t log;
    CHECK(xlink_log_init(&log, bytes, sizeof(bytes), 2) == XLINK_OK);
    uint8_t text[] = {'o', 'k'};
    for (uint8_t i = 0; i < 3; ++i) {
        CHECK(xlink_log_append(&log, i, 4, text, 2) == XLINK_OK);
    }
    CHECK(xlink_log_append(&log, 20, 1, text, 3) == XLINK_NO_SPACE);
    uint32_t now = 20;
    xlink_services_t services = {.log = &log,
                                 .context = &now,
                                 .clock_us = get_clock,
                                 .authorize = allow};
    uint8_t out[32];
    size_t length = 0;
    CHECK(call(&services, 1, XLINK_PORT_LOG_RANGE, NULL, 0, out, sizeof(out),
               &length) == XLINK_OK);
    CHECK(length == 8 && out[0] == 1 && out[4] == 3);
    uint8_t id[4] = {0};
    CHECK(call(&services, 1, XLINK_PORT_LOG_READ, id, 4, out, sizeof(out),
               &length) == XLINK_NOT_FOUND);
    id[0] = 1;
    CHECK(call(&services, 1, XLINK_PORT_LOG_READ, id, 4, out, sizeof(out),
               &length) == XLINK_OK);
    CHECK(length == 8 && out[0] == 1 && out[4] == 4 && out[5] == 2 &&
          memcmp(out + 6, "ok", 2) == 0);
    CHECK(call(&services, 1, XLINK_PORT_CLOCK_SAMPLE, id, 4, out, sizeof(out),
               &length) == XLINK_OK);
    CHECK(length == 12 && out[0] == 1 && out[4] == 20 && out[8] == 21);
}

#if XLINK_HAS_PUBSUB
static xlink_status_t receive_log(void* context, const xlink_msg_t* event) {
    unsigned* count = context;
    CHECK(event->type == XLINK_EVENT && event->port == XLINK_PORT_LOG_EVENT &&
          event->priority == 7);
    CHECK(event->payload_len == 7 && event->payload[0] == 19 &&
          event->payload[4] == 3 && event->payload[5] == 1 &&
          event->payload[6] == 'z');
    ++(*count);
    return XLINK_OK;
}

static void test_live_log(void) {
    unsigned count = 0;
    const xlink_messaging_config_t config = {.node = 10,
                                             .session = 5,
                                             .max_payload = 16,
                                             .emit = receive_log,
                                             .emit_context = &count};
    size_t bytes, alignment;
    xlink_messenger_t* m;
    CHECK(xlink_messaging_requirements(&config, &bytes, &alignment) ==
          XLINK_OK);
    void* workspace = malloc(bytes);
    CHECK(workspace != NULL &&
          xlink_messaging_init(&config, workspace, bytes, &m) == XLINK_OK);
    xlink_log_t log;
    uint8_t buffer[7];
    CHECK(xlink_log_init(&log, buffer, sizeof(buffer), 1) == XLINK_OK);
    CHECK(xlink_log_append(&log, 18, 3, NULL, 0) == XLINK_OK);
    CHECK(xlink_log_append(&log, 19, 3, (const uint8_t*)"z", 1) == XLINK_OK);
    CHECK(xlink_log_publish(&log, m, 42, 0, NULL, 19) == XLINK_NOT_FOUND);
    CHECK(xlink_log_publish(&log, m, 42, 1, NULL, 19) == XLINK_OK &&
          count == 1);
    CHECK(xlink_messaging_destroy(m) == XLINK_OK);
    free(workspace);
}
#endif

#if XLINK_HAS_DISCOVERY
static void test_registry(void) {
    xlink_directory_entry_t rows[2];
    xlink_directory_t dir;
    CHECK(xlink_directory_init(&dir, rows, 2, 40, 40) == XLINK_OK);
    uint8_t claim[22] = {1};
    claim[16] = 7;
    claim[18] = 50;
    uint8_t response[64];
    size_t length;
    uint32_t now = UINT32_MAX - 20;
    xlink_services_t services = {.directory = &dir,
                                 .context = &now,
                                 .clock_ms = get_clock,
                                 .authorize = allow};
    CHECK(call(&services, 1, XLINK_PORT_ASSIGN, claim, sizeof(claim), response,
               0, &length) == XLINK_NO_SPACE);
    CHECK(rows[0].node_id == 0);
    CHECK(call(&services, 1, XLINK_PORT_ASSIGN, claim, sizeof(claim), response,
               sizeof(response), &length) == XLINK_OK);
    CHECK(length == 2 && response[0] == 40);
    CHECK(xlink_node_presence(&rows[0], now) == XLINK_NODE_RESERVED);
    uint16_t id = 0;
    CHECK(xlink_directory_assign(&dir, claim, 7, now, 20, &id) == XLINK_OK &&
          id == 40);
    CHECK(xlink_directory_assign(&dir, claim, 8, now, 20, &id) ==
          XLINK_NO_SPACE);
    xlink_device_info_t info = {.device_uid = {1},
                                .instance_id = 7,
                                .max_payload = 64,
                                .max_transactions = 1,
                                .roles = XLINK_ROLE_LEAF,
                                .heartbeat_ms = 10,
                                .protocol_major = 1};
    uint8_t packet[XLINK_INFO_SIZE];
    CHECK(xlink_info_encode(&info, packet, sizeof(packet)) == XLINK_OK);
    xlink_msg_t event = {.source = 40,
                         .session = 91,
                         .type = XLINK_EVENT,
                         .port = XLINK_PORT_ANNOUNCE,
                         .payload = packet,
                         .payload_len = sizeof(packet)};
    CHECK(xlink_services_observe(&services, &event, now) == XLINK_DENIED);
    CHECK(xlink_directory_observe(&dir, &event, now) == XLINK_OK);
    CHECK(xlink_node_presence(&rows[0], now + 14) == XLINK_NODE_ONLINE);
    CHECK(xlink_node_presence(&rows[0], now + 15) == XLINK_NODE_SUSPECT);
    ++event.session;
    CHECK(xlink_directory_observe(&dir, &event, now) == XLINK_DUPLICATE);
    --event.session;
    packet[0] = 2;
    CHECK(xlink_directory_observe(&dir, &event, now) == XLINK_DUPLICATE);
    CHECK(rows[0].info.device_uid[0] == 1);
    xlink_health_t health = {
        .uptime_ms = 60, .application_state = 4, .health = 3};
    CHECK(xlink_heartbeat_encode(&health, packet, sizeof(packet)) == XLINK_OK);
    event.port = XLINK_PORT_HEARTBEAT;
    event.payload_len = XLINK_HEARTBEAT_SIZE;
    CHECK(xlink_directory_observe(&dir, &event, now + 18) == XLINK_OK);
    CHECK(rows[0].health.application_state == 4 && rows[0].health.health == 3);
    CHECK(xlink_node_presence(&rows[0], now + 47) == XLINK_NODE_SUSPECT);
    CHECK(xlink_node_presence(&rows[0], now + 48) == XLINK_NODE_OFFLINE);
    CHECK(xlink_directory_observe(&dir, &event, now + 48) == XLINK_NOT_FOUND);
    CHECK(xlink_directory_assign(&dir, claim, 8, now + 49, 20, &id) ==
          XLINK_OK);
    CHECK(rows[0].info.instance_id == 8);
}
#endif

#if XLINK_HAS_DISCOVERY && XLINK_HAS_PUBSUB
typedef struct {
    xlink_directory_t* directory;
    uint32_t now_ms;
    uint16_t last_port;
    bool busy;
} publisher_link_t;

static xlink_status_t deliver_event(void* context, const xlink_msg_t* event) {
    publisher_link_t* link = context;
    if (link->busy) {
        return XLINK_BUSY;
    }
    CHECK(event->type == XLINK_EVENT && event->destination == XLINK_BROADCAST);
    link->last_port = event->port;
    return xlink_directory_observe(link->directory, event, link->now_ms);
}

static void test_announcer(void) {
    xlink_directory_t directory;
    xlink_directory_entry_t entries[1];
    CHECK(xlink_directory_init(&directory, entries, 1, 1, 400) == XLINK_OK);
    publisher_link_t link = {
        .directory = &directory, .now_ms = UINT32_MAX - 6, .busy = true};
    xlink_messaging_config_t config = {.node = 30,
                                       .session = 77,
                                       .max_payload = 64,
                                       .emit = deliver_event,
                                       .emit_context = &link};
    size_t bytes, alignment;
    CHECK(xlink_messaging_requirements(&config, &bytes, &alignment) ==
          XLINK_OK);
    void* storage = malloc(bytes);
    CHECK(storage != NULL);
    xlink_messenger_t* messenger;
    CHECK(xlink_messaging_init(&config, storage, bytes, &messenger) ==
          XLINK_OK);
    xlink_health_t health = {.uptime_ms = 777, .health = 5};
    xlink_device_info_t info = {.device_uid = {1, 5},
                                .protocol_major = 1,
                                .max_payload = 64,
                                .heartbeat_ms = 10};
    xlink_announcer_t publisher = {.messenger = messenger,
                                   .info = &info,
                                   .health = &health,
                                   .destination = XLINK_BROADCAST,
                                   .announce_ms = 40};
    uint32_t delay = 30;
    CHECK(xlink_announcer_poll(&publisher, link.now_ms, &delay) == XLINK_BUSY);
    CHECK(delay == 30 && !publisher.announced);
    link.busy = false;
    CHECK(xlink_announcer_poll(&publisher, link.now_ms, &delay) == XLINK_OK);
    CHECK(delay == 0 && link.last_port == XLINK_PORT_ANNOUNCE);
    CHECK(xlink_announcer_poll(&publisher, link.now_ms, &delay) == XLINK_OK);
    CHECK(delay == 10 && link.last_port == XLINK_PORT_HEARTBEAT);
    const xlink_directory_entry_t* e =
        xlink_directory_lookup(&directory, 30, link.now_ms);
    CHECK(e != NULL && e->health.health == 5 && e->info.max_payload == 64);
    link.now_ms += 40;
    CHECK(xlink_announcer_poll(&publisher, link.now_ms, &delay) == XLINK_OK);
    CHECK(delay == 0 && link.last_port == XLINK_PORT_ANNOUNCE);
    link.now_ms += 30;
    CHECK(xlink_directory_expire(&directory, link.now_ms) == 1);
    CHECK(xlink_directory_lookup(&directory, 30, link.now_ms) == NULL);
    CHECK(xlink_directory_expire(&directory, link.now_ms) == 0);
    CHECK(xlink_messaging_destroy(messenger) == XLINK_OK);
    free(storage);
}
#endif

#if XLINK_HAS_STREAM
static xlink_status_t file_size(void* ctx, uint16_t id, uint32_t* size) {
    (void)ctx;
    *size = 8;
    return id == 5U ? XLINK_OK : XLINK_NOT_FOUND;
}

static xlink_status_t file_read(void* ctx, uint16_t id, uint32_t offset,
                                uint8_t* output, size_t size) {
    (void)id;
    memcpy(output, (uint8_t*)ctx + offset, size);
    return XLINK_OK;
}

static xlink_status_t file_write(void* ctx, uint16_t id, uint32_t offset,
                                 const uint8_t* data, size_t size) {
    (void)id;
    memcpy((uint8_t*)ctx + offset, data, size);
    return XLINK_OK;
}

static void test_file(void) {
    uint8_t storage[8] = "hello";
    const xlink_file_ops_t ops = {
        .size = file_size, .read = file_read, .write = file_write};
    xlink_services_t services = {
        .files = &ops, .context = storage, .authorize = allow};
    uint8_t data[8] = {5, 0, 2, 0, 0, 0, 3, 0};
    uint8_t reply[32];
    size_t length;
    CHECK(call(&services, 1, XLINK_PORT_FILE_SIZE, data, 2, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(length == 4 && reply[0] == 8);
    CHECK(call(&services, 1, XLINK_PORT_FILE_READ, data, 8, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(length == 3 && memcmp(reply, "llo", 3) == 0);
    data[2] = 7;
    CHECK(call(&services, 1, XLINK_PORT_FILE_READ, data, 8, reply,
               sizeof(reply), &length) == XLINK_INVALID);
    data[2] = 3;
    data[6] = 'Z';
    CHECK(call(&services, 1, XLINK_PORT_FILE_WRITE, data, 7, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(memcmp(storage, "helZo", 5) == 0);
}
#endif

#if XLINK_HAS_OTA
typedef struct {
    xlink_update_state_t journal;
    uint8_t inactive[8];
    unsigned writes;
    unsigned erases;
    unsigned selections;
    bool fail_save;
} test_flash_t;

static xlink_status_t restore(void* context, xlink_update_state_t* state) {
    *state = ((test_flash_t*)context)->journal;
    return XLINK_OK;
}

static xlink_status_t save(void* context, const xlink_update_state_t* state) {
    test_flash_t* flash = context;
    if (flash->fail_save) {
        flash->fail_save = false;
        return XLINK_IO;
    }
    flash->journal = *state;
    return XLINK_OK;
}

static xlink_status_t prepare(void* context, uint32_t id, uint32_t size) {
    test_flash_t* flash = context;
    CHECK(id != 0 && size == sizeof(flash->inactive));
    ++flash->erases;
    memset(flash->inactive, 0xff, size);
    return XLINK_OK;
}

static xlink_status_t stage_write(void* context, uint32_t offset,
                                  const uint8_t* bytes, size_t size) {
    test_flash_t* flash = context;
    ++flash->writes;
    if (offset > 8 || size > 8 - offset) {
        return XLINK_INVALID;
    }
    memcpy(flash->inactive + offset, bytes, size);
    return XLINK_OK;
}

static xlink_status_t stage_read(void* context, uint32_t offset, uint8_t* bytes,
                                 size_t size) {
    test_flash_t* flash = context;
    if (offset > 8 || size > 8 - offset) {
        return XLINK_INVALID;
    }
    memcpy(bytes, flash->inactive + offset, size);
    return XLINK_OK;
}

static xlink_status_t verify(void* context, uint32_t id, uint32_t size) {
    test_flash_t* flash = context;
    (void)id;
    return size == 8 && memcmp(flash->inactive, "test-ROM", 8) == 0
               ? XLINK_OK
               : XLINK_DENIED;
}

static xlink_status_t select_boot(void* context,
                                  const xlink_update_state_t* state) {
    test_flash_t* flash = context;
    ++flash->selections;
    flash->journal = *state;
    return XLINK_OK;
}

static void test_update(void) {
    test_flash_t flash = {0};
    const xlink_update_ops_t ops = {.load = restore,
                                    .save = save,
                                    .prepare = prepare,
                                    .write = stage_write,
                                    .read = stage_read,
                                    .verify = verify,
                                    .select = select_boot};
    xlink_update_t target = {.ops = &ops, .context = &flash, .capacity = 8};
    xlink_services_t services = {.update = &target, .authorize = allow};
    uint8_t id[4] = {1};
    uint8_t begin[8] = {1, 0, 0, 0, 8};
    uint8_t chunk[12] = {1, 0, 0, 0, 0, 0, 0, 0, 't', 'e', 's', 't'};
    uint8_t reply[32];
    size_t length;
    CHECK(call(&services, 9, XLINK_PORT_UPDATE_BEGIN, begin, 8, reply,
               sizeof(reply), &length) == XLINK_DENIED);
    CHECK(flash.erases == 0);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_BEGIN, begin, 8, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_BEGIN, begin, 8, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(flash.erases == 1);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_FINISH, id, 4, reply,
               sizeof(reply), &length) == XLINK_INVALID);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_ACTIVATE, id, 4, reply,
               sizeof(reply), &length) == XLINK_DENIED);
    flash.fail_save = true;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_WRITE, chunk, 12, reply,
               sizeof(reply), &length) == XLINK_IO);
    xlink_update_t restarted = {.ops = &ops, .context = &flash, .capacity = 8};
    services.update = &restarted;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_PROGRESS, NULL, 0, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(length == 13 && reply[0] == XLINK_UPDATE_WRITING && reply[9] == 0);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_WRITE, chunk, 12, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_WRITE, chunk, 12, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(flash.writes == 2 && flash.journal.committed == 4);
    chunk[8] = 'z';
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_WRITE, chunk, 12, reply,
               sizeof(reply), &length) == XLINK_CORRUPT);
    chunk[4] = 5;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_WRITE, chunk, 12, reply,
               sizeof(reply), &length) == XLINK_INVALID);
    chunk[4] = 4;
    memcpy(chunk + 8, "-ROM", 4);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_WRITE, chunk, 12, reply,
               sizeof(reply), &length) == XLINK_OK);
    flash.inactive[0] ^= 1;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_FINISH, id, 4, reply,
               sizeof(reply), &length) == XLINK_DENIED);
    CHECK(flash.journal.phase == XLINK_UPDATE_WRITING);
    flash.inactive[0] ^= 1;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_FINISH, id, 4, reply,
               sizeof(reply), &length) == XLINK_OK);
    services.update = &target;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_ACTIVATE, id, 4, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_ACTIVATE, id, 4, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(flash.selections == 1 &&
          flash.journal.phase == XLINK_UPDATE_SELECTED);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_ABORT, id, 4, reply,
               sizeof(reply), &length) == XLINK_DENIED);
    begin[0] = 2;
    id[0] = 2;
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_BEGIN, begin, 8, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_ABORT, id, 4, reply,
               sizeof(reply), &length) == XLINK_OK);
    CHECK(call(&services, 1, XLINK_PORT_UPDATE_BEGIN, begin, 8, reply,
               sizeof(reply), &length) == XLINK_DENIED);
}
#endif

int main(void) {
    test_parameter();
    test_clock_log();
#if XLINK_HAS_PUBSUB
    test_live_log();
#endif
#if XLINK_HAS_DISCOVERY
    test_registry();
#endif
#if XLINK_HAS_DISCOVERY && XLINK_HAS_PUBSUB
    test_announcer();
#endif
#if XLINK_HAS_STREAM
    test_file();
#endif
#if XLINK_HAS_OTA
    test_update();
#endif
    return EXIT_SUCCESS;
}
