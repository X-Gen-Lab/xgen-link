/**
 * \file            files.h
 * \brief           Bounded host file and fixture-pipe transfers
 *
 * \author          X-Gen Lab
 */
#ifndef XLINK_ROBOT_FILES_H
#define XLINK_ROBOT_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

bool robot_read_file(const char* path, uint8_t* data, size_t capacity,
                     size_t* size);
bool robot_write_file(const char* path, const uint8_t* data, size_t size);

/* Pipe envelopes carry a little-endian u16 byte count. A reader returns one
 * for a complete record, zero at a clean record boundary, and -1 on error.
 * Both functions borrow caller buffers only until return. */
int robot_read_record(FILE* stream, uint8_t* data, size_t capacity,
                      size_t* size);
bool robot_write_record(FILE* stream, const uint8_t* data, size_t size);

#endif /* XLINK_ROBOT_FILES_H */
