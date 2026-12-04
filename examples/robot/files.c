/**
 * \file            files.c
 * \brief           Exact-length transfers at the native fixture boundary
 *
 * \author          X-Gen Lab
 * \version         2.4.0
 * \date            2026-12-04
 * \copyright       Copyright (c) 2026 X-Gen Lab
 */
#include "files.h"

bool robot_read_file(const char* path, uint8_t* data, size_t capacity,
                     size_t* size) {
    FILE* file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    size_t count = fread(data, 1, capacity, file);
    bool valid = count != 0 && fgetc(file) == EOF && !ferror(file);
    if (fclose(file) != 0 || !valid) {
        return false;
    }
    *size = count;
    return true;
}

bool robot_write_file(const char* path, const uint8_t* data, size_t size) {
    FILE* file = fopen(path, "wb");
    if (!file) {
        return false;
    }
    bool complete = fwrite(data, 1, size, file) == size;
    return fclose(file) == 0 && complete;
}

int robot_read_record(FILE* stream, uint8_t* data, size_t capacity,
                      size_t* size) {
    int low = fgetc(stream);
    if (low == EOF) {
        return ferror(stream) ? -1 : 0;
    }
    int high = fgetc(stream);
    if (high == EOF) {
        return -1;
    }
    size_t count = (unsigned)low | ((unsigned)high << 8);
    if (count == 0 || count > capacity ||
        fread(data, 1, count, stream) != count) {
        return -1;
    }
    *size = count;
    return 1;
}

bool robot_write_record(FILE* stream, const uint8_t* data, size_t size) {
    if (size == 0 || size > UINT16_MAX) {
        return false;
    }
    const uint8_t prefix[2] = {(uint8_t)size, (uint8_t)(size >> 8)};
    return fwrite(prefix, 1, sizeof(prefix), stream) == sizeof(prefix) &&
           fwrite(data, 1, size, stream) == size && fflush(stream) == 0;
}
