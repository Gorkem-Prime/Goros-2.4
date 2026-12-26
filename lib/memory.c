#include "kernel.h"

/* GOROS bellek işlemleri */

void* memset(void* dest, int value, size_t size)
{
    uint8_t* bytes = (uint8_t*)dest;
    uint8_t fill = (uint8_t)value;

    for (size_t i = 0; i < size; i++)
        bytes[i] = fill;

    return dest;
}

void* memcpy(void* dest, const void* src, size_t size)
{
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;

    for (size_t i = 0; i < size; i++)
        d[i] = s[i];

    return dest;
}

void* memmove(void* dest, const void* src, size_t size)
{
    uint8_t* d = (uint8_t*)dest;
    const uint8_t* s = (const uint8_t*)src;

    if (d == s || size == 0)
        return dest;

    if (d < s)
    {
        for (size_t i = 0; i < size; i++)
            d[i] = s[i];
    }
    else
    {
        for (size_t i = size; i > 0; i--)
            d[i - 1] = s[i - 1];
    }

    return dest;
}

int memcmp(const void* a, const void* b, size_t size)
{
    const uint8_t* x = (const uint8_t*)a;
    const uint8_t* y = (const uint8_t*)b;

    for (size_t i = 0; i < size; i++)
    {
        if (x[i] != y[i])
            return (int)x[i] - (int)y[i];
    }

    return 0;
}

void* memchr(const void* ptr, int value, size_t size)
{
    const uint8_t* bytes = (const uint8_t*)ptr;
    uint8_t target = (uint8_t)value;

    for (size_t i = 0; i < size; i++)
    {
        if (bytes[i] == target)
            return (void*)&bytes[i];
    }

    return NULL;
}

void bzero(void* ptr, size_t size)
{
    memset(ptr, 0, size);
}
