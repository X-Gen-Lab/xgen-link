/**
 * \file            main.cpp
 * \brief           Consume the installed, relocated C library from C++17
 * \author          X-Gen Lab
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include <xlink/config.h>
#include <xlink/messaging.h>
#include <xlink/posix.h>
#include <xlink/wire.h>

extern "C" xlink_status_t consumer_encode(uint8_t* data, size_t capacity,
                                          size_t* used);

int main() {
    uint32_t remaining = 17;
    if (xlink_messaging_remaining_sequences(nullptr, &remaining) !=
            XLINK_INVALID ||
        remaining != 17) {
        return 1;
    }
#if XLINK_HAS_POSIX
    if (xlink_posix_flush(nullptr) != XLINK_INVALID) {
        return 1;
    }
#endif
#if XLINK_HAS_SOCKETCAN
    if (xlink_socketcan_read(-1, nullptr) != XLINK_INVALID) {
        return 1;
    }
#endif
    uint8_t data[32]{};
    size_t used{};
    if (consumer_encode(data, sizeof(data), &used) != XLINK_OK) {
        return 1;
    }
    xlink_msg_t decoded{};
    return xlink_wire_decode(data, used, &decoded) == XLINK_OK &&
                   decoded.port == 17 && XLINK_LIBRARY_VERSION[0] == '1'
               ? 0
               : 1;
}
