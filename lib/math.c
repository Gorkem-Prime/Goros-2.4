#include "kernel.h"

/* GOROS tamsayı matematik yardımcıları */

uint64_t math_pow(uint64_t base, uint32_t exponent)
{
    uint64_t result = 1;

    while (exponent > 0)
    {
        if (exponent & 1U)
            result *= base;

        exponent >>= 1;

        if (exponent > 0)
            base *= base;
    }

    return result;
}

uint64_t math_isqrt(uint64_t value)
{
    if (value == 0)
        return 0;

    uint64_t x = value;
    uint64_t y = (x + 1) / 2;

    while (y < x)
    {
        x = y;
        y = (x + value / x) / 2;
    }

    return x;
}

int64_t math_abs(int64_t value)
{
    return (value < 0) ? -value : value;
}

int64_t math_min(int64_t a, int64_t b)
{
    return (a < b) ? a : b;
}

int64_t math_max(int64_t a, int64_t b)
{
    return (a > b) ? a : b;
}

uint64_t math_gcd(uint64_t a, uint64_t b)
{
    while (b != 0)
    {
        uint64_t remainder = a % b;
        a = b;
        b = remainder;
    }

    return a;
}

uint64_t math_lcm(uint64_t a, uint64_t b)
{
    if (a == 0 || b == 0)
        return 0;

    return (a / math_gcd(a, b)) * b;
}
