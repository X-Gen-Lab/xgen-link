/**
 * \file            string.h
 * \brief           Memory primitives for the freestanding ABI fixtures
 * \author          X-Gen Lab
 */
#ifndef XLINK_ABI_STRING_H
#define XLINK_ABI_STRING_H
#include <stddef.h>

void* memcpy(void* out, const void* in, size_t size);
void* memset(void* out, int value, size_t size);
int memcmp(const void* left, const void* right, size_t size);

#endif /* XLINK_ABI_STRING_H */
