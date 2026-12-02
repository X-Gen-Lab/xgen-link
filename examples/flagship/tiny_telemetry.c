/**
 * \file            tiny_telemetry.c
 * \brief           ATtiny85 polled SPI leaf with one ADC2 sampling endpoint
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <avr/io.h>
#include <xlink/bindings.h>
#include <xlink/wire.h>

enum {
    MANAGER = 1,
    SENSOR = 20,
    SAMPLE_PORT = 0x120,
    REPORT_PORT = 0x121,
    PACKET_BYTES = XLINK_WIRE_HEADER_SIZE + 8 + XLINK_WIRE_CRC_SIZE,
    EXCHANGE_BYTES = PACKET_BYTES + 4
};

static struct {
    uint8_t rx[EXCHANGE_BYTES], tx[EXCHANGE_BYTES];
    uint8_t count, bit;
    bool selected, clock;
} s_spi;

static struct {
    uint32_t session;
    uint16_t sequence, threshold, low, high, above;
    bool converting;
} s_sensor;

static void put16(uint8_t* to, uint16_t value) {
    to[0] = (uint8_t)value;
    to[1] = (uint8_t)(value >> 8U);
}

static xlink_status_t sample(void* context, uint32_t peer, const uint8_t* bytes,
                             size_t length) {
    (void)context;
    xlink_msg_t m;
    xlink_status_t status = xlink_wire_decode(bytes, length, &m);
    if (status != XLINK_OK) {
        return status;
    }
    if (peer != MANAGER || m.source != MANAGER || m.destination != SENSOR ||
        m.port != SAMPLE_PORT || m.type != XLINK_DATA || m.flags != 0U ||
        m.extensions_len != 0U || m.session == 0U || m.hops == 0U ||
        m.payload_len != 6U) {
        return XLINK_DENIED;
    }
    const uint8_t* p = m.payload;
    uint32_t session = (uint32_t)p[0] | (uint32_t)p[1] << 8U |
                       (uint32_t)p[2] << 16U | (uint32_t)p[3] << 24U;
    uint16_t threshold = p[4] | ((uint16_t)p[5] << 8U);
    if (session == 0U || threshold > 1023U) {
        return XLINK_INVALID;
    }
    if (s_sensor.converting) {
        return XLINK_BUSY;
    }
    if (s_sensor.session != session) {
        s_sensor.session = session;
        s_sensor.sequence = 0;
        s_sensor.low = 1023;
        s_sensor.high = s_sensor.above = 0;
    }
    s_sensor.threshold = threshold;
    s_sensor.converting = true;
    ADCSRA |= _BV(ADSC);
    return XLINK_OK;
}

static void publish(uint16_t value) {
    uint8_t payload[8], packet[PACKET_BYTES];
    size_t length;
    if (value < s_sensor.low) {
        s_sensor.low = value;
    }
    if (value > s_sensor.high) {
        s_sensor.high = value;
    }
    if (value >= s_sensor.threshold && s_sensor.above != UINT16_MAX) {
        ++s_sensor.above;
    }
    put16(payload, value);
    put16(payload + 2U, s_sensor.low);
    put16(payload + 4U, s_sensor.high);
    put16(payload + 6U, s_sensor.above);
    const xlink_msg_t m = {.type = XLINK_DATA,
                           .priority = 4,
                           .hops = 1,
                           .source = SENSOR,
                           .destination = MANAGER,
                           .port = REPORT_PORT,
                           .sequence = s_sensor.sequence,
                           .session = s_sensor.session,
                           .payload = payload,
                           .payload_len = sizeof(payload)};
    if (xlink_wire_encode(&m, packet, sizeof(packet), &length) == XLINK_OK &&
        xlink_spi_encode(packet, length, s_spi.tx, sizeof(s_spi.tx)) ==
            XLINK_OK) {
        ++s_sensor.sequence;
    }
}

static void miso(void) {
    bool high = s_spi.count < EXCHANGE_BYTES &&
                (s_spi.tx[s_spi.count] & (0x80U >> s_spi.bit)) != 0U;
    if (high) {
        PORTB |= _BV(PB1);
    } else {
        PORTB &= (uint8_t)~_BV(PB1);
    }
}

/* Sample one bus state per main-loop iteration. CS rising commits exactly one
 * complete exchange; a truncated read leaves the staged report intact. */
static void poll_bus(void) {
    uint8_t pins = PINB;
    bool clock = (pins & _BV(PB2)) != 0U;
    if ((pins & _BV(PB3)) != 0U) {
        if (s_spi.selected) {
            DDRB &= (uint8_t)~_BV(PB1);
            PORTB &= (uint8_t)~_BV(PB1);
            s_spi.selected = false;
            if (s_spi.count == EXCHANGE_BYTES && s_spi.bit == 0U) {
                (void)xlink_spi_encode(NULL, 0, s_spi.tx, sizeof(s_spi.tx));
                (void)xlink_spi_input(PACKET_BYTES, MANAGER, s_spi.rx,
                                      sizeof(s_spi.rx), sample, NULL);
            }
        }
        /* Keep the outgoing frame stable from CS falling until CS rising. */
        if (s_sensor.converting && (ADCSRA & _BV(ADSC)) == 0U) {
            s_sensor.converting = false;
            publish(ADC);
        }
    } else if (!s_spi.selected && !clock) {
        s_spi.count = s_spi.bit = 0U;
        s_spi.selected = true;
        s_spi.clock = false;
        miso();
        DDRB |= _BV(PB1);
    } else if (s_spi.selected && clock != s_spi.clock) {
        s_spi.clock = clock;
        if (clock) {
            if (s_spi.count < EXCHANGE_BYTES) {
                uint8_t* byte = &s_spi.rx[s_spi.count];
                *byte = (uint8_t)((uint8_t)(*byte << 1U) |
                                  ((pins & _BV(PB0)) != 0U ? 1U : 0U));
            }
            if (++s_spi.bit == 8U) {
                s_spi.bit = 0U;
                if (s_spi.count <= EXCHANGE_BYTES) {
                    ++s_spi.count;
                }
            }
        } else {
            miso();
        }
    }
}

int main(void) {
    PORTB =
        _BV(PB3); /* CS idles high; MISO stays high impedance until selected. */
    DIDR0 = _BV(ADC2D);
    ADMUX = _BV(MUX1); /* PB4/ADC2 referenced to VCC. */
    ADCSRA = _BV(ADEN) | _BV(ADPS1) | _BV(ADPS0); /* 125 kHz at 1 MHz. */
    (void)xlink_spi_encode(NULL, 0, s_spi.tx, sizeof(s_spi.tx));
    for (;;) {
        poll_bus();
    }
}
