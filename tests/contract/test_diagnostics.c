/**
 * \file            test_diagnostics.c
 * \brief           Trace ring pressure, evidence geometry and export fixture
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <stdio.h>
#include <string.h>
#include <xlink/diagnostics/trace.h>

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "%d: %s\n", __LINE__, #expr);                      \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static const xlink_trace_origin_t observer = {
    .domain = 1, .node = 513, .generation = 11, .clock_domain = 50};

static xlink_trace_event_t sample(uint64_t now, uint8_t stage) {
    return (xlink_trace_event_t){
        .timestamp_us = now,
        .link_id = 1,
        .link_generation = 11,
        .serial = UINT32_C(0x01020304),
        .source = {.generation = 9, .domain = 1, .node = 258, .endpoint = 65},
        .target = {.generation = 11, .domain = 1, .node = 513, .endpoint = 81},
        .flow_id = 70002,
        .stage = stage,
        .kind = 0xa1};
}

static int ring_contract(void) {
    xlink_trace_t trace = {0};
    xlink_trace_event_t storage[2];
    xlink_trace_event_t e = sample(10, XLINK_TRACE_OBSERVED);
    CHECK(xlink_trace_init(&trace, storage, 2, &observer) == XLINK_OK);
    CHECK(xlink_trace_init(&trace, storage, 2, &observer) == XLINK_BUSY);
    CHECK(xlink_trace_emit(&trace, &e) == XLINK_OK);
    e = sample(20, XLINK_TRACE_RECEIVED);
    CHECK(xlink_trace_emit(&trace, &e) == XLINK_OK);
    e = sample(30, XLINK_TRACE_ADOPTED);
    CHECK(xlink_trace_emit(&trace, &e) == XLINK_NO_SPACE);
    CHECK(xlink_trace_deinit(&trace) == XLINK_BUSY);
    uint8_t digest[XLINK_TRACE_MANIFEST_DIGEST_BYTES] = {0x12};
    uint8_t header[XLINK_TRACE_HEADER_BYTES];
    memset(header, 0xff, sizeof(header));
    CHECK(xlink_trace_encode_header(&trace, digest, 2, header,
                                    sizeof(header) - 1U) == XLINK_NO_SPACE &&
          header[0] == 0xff);
    CHECK(xlink_trace_encode_header(&trace, digest, 2, header,
                                    sizeof(header)) == XLINK_OK);
    CHECK(!memcmp(header, "XLTR\x01\x50\x48\x00\x12", 9) && header[40] == 11 &&
          header[56] == 2 && header[64] == 1 && header[72] == 2 &&
          header[76] == 2);
    xlink_trace_metrics_t stats;
    CHECK(xlink_trace_metrics(&trace, &stats) == XLINK_OK &&
          stats.captured == 2 && stats.dropped == 1 && stats.high_water == 2 &&
          stats.pending == 2);
    xlink_trace_event_t row;
    CHECK(xlink_trace_read(&trace, &row) == XLINK_OK &&
          row.timestamp_us == 10 && row.stage == XLINK_TRACE_OBSERVED);
    CHECK(xlink_trace_emit(
              &trace, &(xlink_trace_event_t){.timestamp_us = 29,
                                             .stage = XLINK_TRACE_STATE}) ==
          XLINK_INVALID);
    e.timestamp_us = 31;
    e.target.generation = 0;
    CHECK(xlink_trace_emit(&trace, &e) == XLINK_INVALID);
    e.target.generation = 11;
    CHECK(xlink_trace_emit(&trace, &e) == XLINK_OK);
    CHECK(xlink_trace_read(&trace, &row) == XLINK_OK &&
          row.timestamp_us == 20 && row.stage == XLINK_TRACE_RECEIVED);
    CHECK(xlink_trace_read(&trace, &row) == XLINK_OK &&
          row.timestamp_us == 31 && row.stage == XLINK_TRACE_ADOPTED);
    CHECK(xlink_trace_read(&trace, &row) == XLINK_NOT_FOUND &&
          row.timestamp_us == 31);
    uint8_t record[XLINK_TRACE_RECORD_BYTES];
    memset(record, 0xff, sizeof(record));
    CHECK(xlink_trace_encode_event(&row, record, sizeof(record) - 1U) ==
              XLINK_NO_SPACE &&
          record[0] == 0xff);
    CHECK(xlink_trace_encode_event(&row, record, sizeof(record)) == XLINK_OK);
    CHECK(record[0] == 31 && !memcmp(record + 16, "\x04\x03\x02\x01", 4) &&
          record[58] == 2 && record[59] == 1 && record[68] == 1 &&
          record[70] == 4 && record[71] == 0xa1);
    CHECK(xlink_trace_deinit(&trace) == XLINK_OK);
    return 0;
}

static int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    return ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
}

static int export_fixture(const char* path, const char* hash) {
    uint8_t digest[XLINK_TRACE_MANIFEST_DIGEST_BYTES];
    CHECK(strlen(hash) == 2U * sizeof(digest));
    for (size_t i = 0; i < sizeof(digest); ++i) {
        int high = hex_digit(hash[2U * i]);
        int low = hex_digit(hash[2U * i + 1U]);
        CHECK(high >= 0 && low >= 0);
        digest[i] = (uint8_t)((high << 4U) | low);
    }
    xlink_trace_t trace = {0};
    xlink_trace_event_t events[5];
    CHECK(xlink_trace_init(&trace, events, 5, &observer) == XLINK_OK);
    for (uint8_t stage = XLINK_TRACE_OBSERVED; stage <= XLINK_TRACE_ADOPTED;
         ++stage) {
        xlink_trace_event_t e = sample(10U * stage, stage);
        CHECK(xlink_trace_emit(&trace, &e) == XLINK_OK);
    }
    xlink_trace_event_t older = sample(50, XLINK_TRACE_ADOPTED);
    older.target.generation = 10;
    CHECK(xlink_trace_emit(&trace, &older) == XLINK_OK);
    older.timestamp_us = 51;
    CHECK(xlink_trace_emit(&trace, &older) == XLINK_NO_SPACE);
    FILE* out = fopen(path, "wb");
    CHECK(out);
    uint8_t header[XLINK_TRACE_HEADER_BYTES];
    uint8_t wire[XLINK_TRACE_RECORD_BYTES];
    int failed = xlink_trace_encode_header(&trace, digest, 5, header,
                                           sizeof(header)) != XLINK_OK ||
                 fwrite(header, sizeof(header), 1, out) != 1;
    for (unsigned i = 0; i < 5U && !failed; ++i) {
        xlink_trace_event_t e;
        failed = xlink_trace_read(&trace, &e) != XLINK_OK ||
                 xlink_trace_encode_event(&e, wire, sizeof(wire)) != XLINK_OK ||
                 fwrite(wire, sizeof(wire), 1, out) != 1;
    }
    CHECK(fclose(out) == 0 && !failed);
    return 0;
}

int main(int argc, char** argv) {
    return argc == 3 ? export_fixture(argv[1], argv[2]) : ring_contract();
}
