/**
 * \file            uart.c
 * \brief           Consume the UART framing from an installed SDK
 * \author          X-Gen Lab
 * \version         3.0.0
 * \date            2026-12-05
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <string.h>
#include <xlink/bindings/uart/uart.h>

int main(void) {
    const uint8_t data[] = {0xc0, 0xdb};
    const uint8_t prefix[] = {0xdb, 0xdc, 0xdb, 0xdd};
    uint8_t encoded[13];
    size_t capacity = 0, written = 0;
    if (xlink_uart_capacity(sizeof(data), &capacity) != XLINK_OK ||
        capacity != sizeof(encoded) ||
        xlink_uart_encode(data, sizeof(data), encoded, sizeof(encoded),
                          &written) != XLINK_OK) {
        return 1;
    }
    return written >= sizeof(prefix) + 5U && encoded[written - 1U] == 0xc0 &&
                   memcmp(encoded, prefix, sizeof(prefix)) == 0
               ? 0
               : 2;
}
