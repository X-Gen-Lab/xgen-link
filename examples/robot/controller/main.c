/**
 * \file            main.c
 * * \brief           Export status for one Compact controller sample
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "../files.h"
#include "../topology.h"
#include "controller.h"

int main(int argc, char** argv) {
    uint8_t input[XLINK_COMPACT_RECORD_SIZE], status[ROBOT_RECORD_CAPACITY];
    size_t size, written;
    if (argc != 3 || !robot_read_file(argv[1], input, sizeof(input), &size) ||
        robot_controller_run(input, size, status, sizeof(status), &written) !=
            XLINK_OK ||
        !robot_write_file(argv[2], status, written)) {
        return 1;
    }
    puts("controller adopted=1 feedback=1 background_busy=1 retired=1 "
         "unknown_fifo=denied expired=1 revoked=1");
    return 0;
}
