/**
 * \file            test_fabric_evidence.c
 * \brief           Fabric trace capture contract and cross-device fixture
 * \author          X-Gen Lab
 * \version         5.0.0
 * \date            2026-12-11
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/fabric/evidence.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static const xlink_fabric_evidence_producer_t driver = {
    .id = 123,
    .role = XLINK_FABRIC_EVIDENCE_DRIVER,
    .origin = {.clock_domain = 10, .domain = 1, .node = 258, .generation = 9},
    .boot_incarnation = 3,
    .domain_generation = 6,
    .manifest_sha256 = {0x12},
    .firmware_sha256 = {0xab},
};

static const xlink_fabric_evidence_producer_t app = {
    .id = 321,
    .role = XLINK_FABRIC_EVIDENCE_APPLICATION,
    .origin = {.clock_domain = 20, .domain = 1, .node = 513, .generation = 11},
    .boot_incarnation = 4,
    .domain_generation = 8,
    .manifest_sha256 = {0x12},
    .firmware_sha256 = {0xcd},
};

static xlink_trace_event_t sample(uint64_t now, uint8_t stage) {
    return (xlink_trace_event_t){
        .timestamp_us = now,
        .link_id = 1,
        .link_generation = 11,
        .serial = 42,
        .source = {.generation = 9, .domain = 1, .node = 258, .endpoint = 65},
        .target = {.generation = 11, .domain = 1, .node = 513, .endpoint = 81},
        .flow_id = 70002,
        .stage = stage,
        .kind = 0xa1};
}

static int capture_contract(void) {
    xlink_fabric_evidence_t evidence = {0};
    xlink_trace_event_t events[1];
    xlink_fabric_evidence_annotation_t annotations[1];
    unsigned char head[XLINK_FABRIC_EVIDENCE_HEADER_BYTES];
    unsigned char record[XLINK_FABRIC_EVIDENCE_RECORD_BYTES];
    CHECK(xlink_fabric_evidence_init(&evidence, events, annotations, 1U,
                                     &driver) == XLINK_OK);
    CHECK(xlink_fabric_evidence_init(&evidence, events, annotations, 1U,
                                     &driver) == XLINK_BUSY);
    xlink_fabric_evidence_id_t id = {0};
    xlink_trace_event_t event = sample(10U, XLINK_TRACE_ADOPTED);
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, NULL, &id) ==
              XLINK_DENIED &&
          id.sequence == 0U);
    event.stage = XLINK_FABRIC_EVIDENCE_SUBMITTED;
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, NULL, &id) ==
              XLINK_OK &&
          id.producer == 123U && id.boot_incarnation == 3U &&
          id.domain_generation == 6U && id.sequence == 1U);
    event = sample(20U, XLINK_FABRIC_EVIDENCE_DRIVER_COMPLETED);
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, &id, NULL) ==
          XLINK_NO_SPACE);
    CHECK(xlink_fabric_evidence_deinit(&evidence) == XLINK_BUSY);
    memset(head, 0xff, sizeof(head));
    CHECK(xlink_fabric_evidence_encode_header(
              &evidence, 1U, head, sizeof(head) - 1U) == XLINK_NO_SPACE &&
          head[0] == 0xffU);
    CHECK(xlink_fabric_evidence_encode_header(&evidence, 1U, head,
                                              sizeof(head)) == XLINK_OK);
    CHECK(!memcmp(head, "XLFX\x01\x8c\x70\x00\x12", 9U) && head[40] == 0xabU &&
          head[108] == 1U && head[116] == 1U && head[124] == 2U &&
          head[132] == 1U && head[134] == 1U && head[136] == 1U &&
          head[138] == 1U);
    memset(record, 0xff, sizeof(record));
    CHECK(xlink_fabric_evidence_read(&evidence, record, sizeof(record) - 1U) ==
              XLINK_NO_SPACE &&
          record[0] == 0xffU);
    CHECK(xlink_fabric_evidence_read(&evidence, record, sizeof(record)) ==
              XLINK_OK &&
          record[0] == 10U && record[70] == XLINK_FABRIC_EVIDENCE_SUBMITTED &&
          record[72] == 1U && record[80] == 0U);
    CHECK(xlink_fabric_evidence_read(&evidence, record, sizeof(record)) ==
              XLINK_NOT_FOUND &&
          record[72] == 1U);
    event.timestamp_us = 19U;
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, &id, NULL) ==
          XLINK_INVALID);
    event.timestamp_us = 21U;
    xlink_fabric_evidence_id_t future = id;
    future.sequence = 3U;
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, &future, NULL) ==
          XLINK_INVALID);
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, &id, NULL) == XLINK_OK);
    CHECK(xlink_fabric_evidence_read(&evidence, record, sizeof(record)) ==
              XLINK_OK &&
          record[72] == 3U && record[80] == 123U && record[88] == 3U &&
          record[96] == 6U && record[104] == 1U);
    CHECK(xlink_fabric_evidence_deinit(&evidence) == XLINK_OK);

    CHECK(xlink_fabric_evidence_init(&evidence, events, annotations, 1U,
                                     &app) == XLINK_OK);
    event = sample(5U, XLINK_TRACE_ADOPTED);
    event.target.generation = 10U;
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, NULL, NULL) ==
          XLINK_DENIED);
    event.target.generation = 11U;
    CHECK(xlink_fabric_evidence_emit(&evidence, &event, NULL, NULL) ==
          XLINK_OK);
    CHECK(xlink_fabric_evidence_read(&evidence, record, sizeof(record)) ==
          XLINK_OK);
    CHECK(xlink_fabric_evidence_deinit(&evidence) == XLINK_OK);
    return 0;
}

static int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    return ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
}

static int export(const char* path, xlink_fabric_evidence_t* evidence,
                  uint16_t count) {
    uint8_t header[XLINK_FABRIC_EVIDENCE_HEADER_BYTES];
    uint8_t record[XLINK_FABRIC_EVIDENCE_RECORD_BYTES];
    CHECK(xlink_fabric_evidence_encode_header(evidence, count, header,
                                              sizeof(header)) == XLINK_OK);
    FILE* out = fopen(path, "wb");
    CHECK(out);
    int failed = fwrite(header, sizeof(header), 1U, out) != 1U;
    for (uint16_t i = 0U; !failed && i < count; ++i) {
        failed = xlink_fabric_evidence_read(evidence, record, sizeof(record)) !=
                     XLINK_OK ||
                 fwrite(record, sizeof(record), 1U, out) != 1U;
    }
    CHECK(fclose(out) == 0 && !failed);
    return 0;
}

static int export_fixture(const char* driver_file, const char* app_file,
                          const char* digest) {
    xlink_fabric_evidence_t tx = {0}, rx = {0};
    xlink_trace_event_t tx_events[4], rx_events[2];
    xlink_fabric_evidence_annotation_t tx_ann[4], rx_ann[2];
    xlink_fabric_evidence_producer_t tx_origin = driver, rx_origin = app;
    CHECK(strlen(digest) == 2U * XLINK_TRACE_MANIFEST_DIGEST_BYTES);
    for (size_t i = 0U; i < XLINK_TRACE_MANIFEST_DIGEST_BYTES; ++i) {
        int high = hex_digit(digest[2U * i]);
        int low = hex_digit(digest[2U * i + 1U]);
        CHECK(high >= 0 && low >= 0);
        tx_origin.manifest_sha256[i] = (uint8_t)((high << 4U) | low);
        rx_origin.manifest_sha256[i] = tx_origin.manifest_sha256[i];
    }
    CHECK(xlink_fabric_evidence_init(&tx, tx_events, tx_ann, 4U, &tx_origin) ==
          XLINK_OK);
    CHECK(xlink_fabric_evidence_init(&rx, rx_events, rx_ann, 2U, &rx_origin) ==
          XLINK_OK);

    xlink_fabric_evidence_id_t submitted, driven, adopted;
    xlink_trace_event_t e = sample(100U, XLINK_FABRIC_EVIDENCE_SUBMITTED);
    CHECK(xlink_fabric_evidence_emit(&tx, &e, NULL, &submitted) == XLINK_OK);
    e = sample(102U, XLINK_FABRIC_EVIDENCE_DRIVER_COMPLETED);
    CHECK(xlink_fabric_evidence_emit(&tx, &e, &submitted, &driven) == XLINK_OK);
    e = (xlink_trace_event_t){.timestamp_us = 103U,
                              .stage = XLINK_FABRIC_EVIDENCE_RESOURCE_PEAK,
                              .serial = 3U,
                              .correlation = 4U,
                              .detail = 2U};
    CHECK(xlink_fabric_evidence_emit(&tx, &e, NULL, NULL) == XLINK_OK);
    e = (xlink_trace_event_t){.timestamp_us = 103U,
                              .stage = XLINK_FABRIC_EVIDENCE_FAULTED,
                              .detail = 8U};
    CHECK(xlink_fabric_evidence_emit(&tx, &e, NULL, NULL) == XLINK_OK);
    e.timestamp_us = 104U;
    CHECK(xlink_fabric_evidence_emit(&tx, &e, NULL, NULL) == XLINK_NO_SPACE);

    e = sample(12U, XLINK_TRACE_ADOPTED);
    CHECK(xlink_fabric_evidence_emit(&rx, &e, &driven, &adopted) == XLINK_OK);
    e = sample(16U, XLINK_TRACE_COMPLETED);
    CHECK(xlink_fabric_evidence_emit(&rx, &e, &adopted, NULL) == XLINK_OK);
    CHECK(export(driver_file, &tx, 4U) == 0);
    CHECK(export(app_file, &rx, 2U) == 0);
    CHECK(xlink_fabric_evidence_deinit(&tx) == XLINK_OK);
    CHECK(xlink_fabric_evidence_deinit(&rx) == XLINK_OK);
    return 0;
}

int main(int argc, char** argv) {
    return argc == 4 ? export_fixture(argv[1], argv[2], argv[3])
                     : capture_contract();
}
