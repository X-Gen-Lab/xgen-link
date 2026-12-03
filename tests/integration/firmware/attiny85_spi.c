/**
 * \file            attiny85_spi.c
 * \brief           Drive a real ATtiny85 ELF through the simulated SPI pins
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <simavr/avr_adc.h>
#include <simavr/avr_ioport.h>
#include <simavr/sim_core.h>
#include <simavr/sim_elf.h>
#include <stdio.h>
#include <string.h>
#include <xlink/bindings.h>
#include <xlink/wire.h>

enum { PACKET_BYTES = 30, EXCHANGE_BYTES = 34, SRAM_BYTES = 512 };

enum { MOSI = 0, MISO = 1, SCK = 2, SELECT = 3 };

enum { MANAGER = 1, SENSOR = 20, SAMPLE_PORT = 0x120, REPORT_PORT = 0x121 };

typedef struct {
    avr_t* cpu;
    avr_irq_t* pins;
    avr_ioport_external_t driven;
    avr_irq_t* analog;
    unsigned millivolts;
    uint16_t lowest_sp;
} bench_t;

typedef struct {
    bool present;
    uint32_t session;
    uint16_t sequence;
    unsigned latest, low, high, above;
} report_t;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #expr);       \
            return false;                                                      \
        }                                                                      \
    } while (0)

/* Preserve externally driven levels while the target rewrites DDR or PORT.
 * simavr uses the external mask when it resolves pull-ups and bus direction. */
static void drive(bench_t* b, unsigned pin, bool high) {
    unsigned mask = 1U << pin;
    if (high) {
        b->driven.value = (uint8_t)(b->driven.value | mask);
    } else {
        b->driven.value = (uint8_t)(b->driven.value & ~mask);
    }
    avr_ioctl(b->cpu, AVR_IOCTL_IOPORT_SET_EXTERNAL('B'), &b->driven);
    avr_raise_irq(b->pins + pin, high);
}

static void conversion(avr_irq_t* irq, uint32_t value, void* context) {
    (void)irq;
    (void)value;
    bench_t* bench = context;
    avr_raise_irq(bench->analog, bench->millivolts);
}

static bool advance(bench_t* b, unsigned cycles) {
    avr_cycle_count_t until = b->cpu->cycle + cycles;
    while (b->cpu->cycle < until) {
        if (avr_run(b->cpu) != cpu_Running) {
            return false;
        }
        uint16_t sp = _avr_sp_get(b->cpu);
        if (sp < b->lowest_sp) {
            b->lowest_sp = sp;
        }
    }
    return true;
}

/* Mode 0, MSB first. All application I/O crosses simulated pins or ADC. */
static bool exchange(bench_t* b, const uint8_t* send, uint8_t* received,
                     size_t bits) {
    memset(received, 0, EXCHANGE_BYTES);
    drive(b, SELECT, false);
    CHECK(advance(b, 128));
    for (size_t i = 0; i < bits; ++i) {
        uint8_t mask = (uint8_t)(0x80U >> (i % 8U));
        size_t byte = i / 8U;
        bool mosi = byte < EXCHANGE_BYTES && (send[byte] & mask) != 0U;
        drive(b, MOSI, mosi);
        CHECK(advance(b, 128));
        drive(b, SCK, true);
        avr_ioport_state_t port = {0};
        CHECK(avr_ioctl(b->cpu, AVR_IOCTL_IOPORT_GETSTATE('B'), &port) == 0);
        if (byte < EXCHANGE_BYTES && (port.pin & (1U << MISO)) != 0U) {
            received[byte] |= mask;
        }
        CHECK(advance(b, 128));
        drive(b, SCK, false);
    }
    CHECK(advance(b, 128));
    drive(b, SELECT, true);
    CHECK(advance(b, 40000));
    avr_ioport_state_t port = {0};
    CHECK(avr_ioctl(b->cpu, AVR_IOCTL_IOPORT_GETSTATE('B'), &port) == 0);
    CHECK((port.ddr & (1U << MISO)) == 0U);
    return true;
}

static unsigned read16(const uint8_t* bytes) {
    return bytes[0] | (unsigned)bytes[1] << 8U;
}

static xlink_status_t collect(void* ctx, uint32_t neighbor,
                              const uint8_t* packet, size_t length) {
    report_t* out = ctx;
    xlink_msg_t m;
    if (neighbor != SENSOR ||
        xlink_wire_decode(packet, length, &m) != XLINK_OK ||
        m.source != SENSOR || m.destination != MANAGER ||
        m.port != REPORT_PORT || m.type != XLINK_DATA || m.hops != 1U ||
        m.flags != 0 || m.extensions_len != 0 || m.payload_len != 8U) {
        return XLINK_CORRUPT;
    }
    *out = (report_t){.present = true,
                      .session = m.session,
                      .sequence = m.sequence,
                      .latest = read16(m.payload),
                      .low = read16(m.payload + 2U),
                      .high = read16(m.payload + 4U),
                      .above = read16(m.payload + 6U)};
    return XLINK_OK;
}

static bool read_report(bench_t* b, const uint8_t* out, report_t* report) {
    uint8_t incoming[EXCHANGE_BYTES];
    CHECK(exchange(b, out, incoming, 8U * EXCHANGE_BYTES));
    *report = (report_t){0};
    CHECK(xlink_spi_input(PACKET_BYTES, SENSOR, incoming, sizeof(incoming),
                          collect, report) == XLINK_OK);
    return true;
}

static bool command(xlink_msg_t* msg, uint8_t* result, bool damage_wire) {
    uint8_t packet[PACKET_BYTES];
    size_t size;
    CHECK(xlink_wire_encode(msg, packet, sizeof(packet), &size) == XLINK_OK);
    if (damage_wire) {
        packet[size - 1U] ^= 1U;
    }
    CHECK(xlink_spi_encode(packet, size, result, EXCHANGE_BYTES) == XLINK_OK);
    return true;
}

static bool exercise(bench_t* b) {
    uint8_t idle[EXCHANGE_BYTES], write[EXCHANGE_BYTES],
        ignored[EXCHANGE_BYTES];
    uint8_t demand[] = {0x78, 0x56, 0x34, 0x12, 0x00, 0x02};
    xlink_msg_t m = {.type = XLINK_DATA,
                     .hops = 1,
                     .source = MANAGER,
                     .destination = SENSOR,
                     .port = SAMPLE_PORT,
                     .session = 3,
                     .payload = demand,
                     .payload_len = sizeof(demand)};
    report_t report;
    CHECK(xlink_spi_encode(NULL, 0, idle, sizeof(idle)) == XLINK_OK);
    CHECK(read_report(b, idle, &report) && !report.present);

    xlink_msg_t rejected[] = {m, m, m, m, m, m};
    rejected[0].source++;
    rejected[1].destination++;
    rejected[2].port++;
    rejected[3].flags = XLINK_F_RELIABLE;
    rejected[4].hops = 0;
    rejected[5].payload_len--;
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        CHECK(command(&rejected[i], write, false));
        CHECK(read_report(b, write, &report) && !report.present);
        CHECK(read_report(b, idle, &report) && !report.present);
    }
    CHECK(
        command(&m, write, true)); /* Bad Wire CRC inside a valid SPI record. */
    CHECK(read_report(b, write, &report) && !report.present);
    CHECK(read_report(b, idle, &report) && !report.present);
    CHECK(command(&m, write, false));
    write[2] ^= 1U; /* Bad link CRC. */
    CHECK(read_report(b, write, &report) && !report.present);
    CHECK(read_report(b, idle, &report) && !report.present);
    CHECK(command(&m, write, false));
    CHECK(exchange(b, write, ignored, 8U * EXCHANGE_BYTES - 1U));
    CHECK(read_report(b, idle, &report) && !report.present);
    CHECK(exchange(b, write, ignored, 8U * EXCHANGE_BYTES + 1U));
    CHECK(read_report(b, idle, &report) && !report.present);
    b->millivolts = 1000;
    CHECK(read_report(b, write, &report) && !report.present);
    /* A truncated read must leave the complete outgoing packet available. */
    CHECK(exchange(b, idle, ignored, 17));
    CHECK(read_report(b, idle, &report) && report.present);
    CHECK(report.session == UINT32_C(0x12345678) && report.sequence == 0U &&
          report.latest >= 204 && report.latest <= 205 &&
          report.high == report.latest && report.low == report.latest &&
          report.above == 0U);
    unsigned low = report.latest;
    b->millivolts = 4000;
    CHECK(read_report(b, write, &report) && !report.present);
    CHECK(read_report(b, idle, &report) && report.present &&
          report.session == UINT32_C(0x12345678) && report.sequence == 1U &&
          report.latest >= 818 && report.latest <= 819 &&
          report.high == report.latest && report.low == low &&
          report.above == 1U);
    printf("ADC counts at 1000/4000 mV: %u/%u; above threshold: %u\n", low,
           report.latest, report.above);
    demand[0]++;
    CHECK(command(&m, write, false));
    CHECK(read_report(b, write, &report) && !report.present);
    CHECK(read_report(b, idle, &report) && report.present &&
          report.session == UINT32_C(0x12345679) && report.sequence == 0U &&
          report.low == report.latest && report.high == report.latest &&
          report.above == 1U);
    CHECK(read_report(b, idle, &report) && !report.present);
    return true;
}

int main(int argc, char** argv) {
    elf_firmware_t image = {0};
    if (argc != 2 || elf_read_firmware(argv[1], &image) != 0) {
        return 1;
    }
    bench_t b = {.cpu = avr_make_mcu_by_name("attiny85")};
    if (b.cpu == NULL || avr_init(b.cpu) != 0) {
        return 1;
    }
    b.cpu->run_cycle_limit = 1; /* Observe SP after each instruction. */
    b.cpu->frequency = 1000000;
    b.cpu->vcc = b.cpu->avcc = b.cpu->aref = 5000;
    b.lowest_sp = b.cpu->ramend;
    avr_load_firmware(b.cpu, &image);
    b.pins = avr_io_getirq(b.cpu, AVR_IOCTL_IOPORT_GETIRQ('B'), 0);
    b.analog = avr_io_getirq(b.cpu, AVR_IOCTL_ADC_GETIRQ, ADC_IRQ_ADC2);
    avr_irq_t* trigger =
        avr_io_getirq(b.cpu, AVR_IOCTL_ADC_GETIRQ, ADC_IRQ_OUT_TRIGGER);
    if (b.pins == NULL || b.analog == NULL || trigger == NULL) {
        return 1;
    }
    avr_irq_register_notify(trigger, conversion, &b);
    b.driven.name = 'B';
    b.driven.mask = (1U << SELECT) | (1U << SCK) | (1U << MOSI);
    drive(&b, SELECT, true);
    bool passed = advance(&b, 40000) && exercise(&b);
    unsigned stack = b.cpu->ramend - b.lowest_sp;
    unsigned ram = image.datasize + image.bsssize;
    passed = passed && ram + stack <= SRAM_BYTES && image.flashsize <= 8192U;
    if (passed) {
        printf("ATtiny85 SPI telemetry PASS; ELF flash=%u static SRAM=%u"
               " observed stack=%u headroom=%u bytes\n",
               image.flashsize, ram, stack, SRAM_BYTES - ram - stack);
    }
    avr_terminate(b.cpu);
    return passed ? 0 : 1;
}
