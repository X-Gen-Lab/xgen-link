/**
 * \file            spi.c
 * \brief           Consume installed SPI cell geometry
 * \author          X-Gen Lab
 * \version         4.0.0
 * \date            2026-12-09
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/bindings/spi/spi.h>

int main(void) {
    size_t width;
    return xlink_spi_capacity(32, &width) == XLINK_OK && width == 38U ? 0 : 1;
}
