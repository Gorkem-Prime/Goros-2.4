#include "kernel.h"

/* GOROS metin işlemleri */

size_t strlen(const char* str)
{
    size_t length = 0;

    if (str == NULL)
        return 0;

    while (str[length] != '\0')
        length++;

    return length;
}

int strcmp(const char* a, const char* b)
{
    if (a == NULL || b == NULL)
        return (a == b) ? 0 : (a == NULL ? -1 : 1);

    while (*a != '\0' && *a == *b)
    {
        a++;
        b++;
    }

    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int strncmp(const char* a, const char* b, size_t n)
{
    if (n == 0)
        return 0;

    if (a == NULL || b == NULL)
        return (a == b) ? 0 : (a == NULL ? -1 : 1);

    for (size_t i = 0; i < n; i++)
    {
        if (a[i] != b[i] || a[i] == '\0')
            return (int)(uint8_t)a[i] - (int)(uint8_t)b[i];
    }

    return 0;
}

char* strcpy(char* dst, const char* src)
{
    char* result = dst;

    if (dst == NULL || src == NULL)
        return dst;

    while ((*dst++ = *src++) != '\0')
    {
    }

    return result;
}

char* strncpy(char* dst, const char* src, size_t n)
{
    size_t i = 0;

    if (dst == NULL || src == NULL)
        return dst;

    for (; i < n && src[i] != '\0'; i++)
        dst[i] = src[i];

    for (; i < n; i++)
        dst[i] = '\0';

    return dst;
}

char* strcat(char* dst, const char* src)
{
    if (dst == NULL || src == NULL)
        return dst;

    char* end = dst + strlen(dst);

    while ((*end++ = *src++) != '\0')
    {
    }

    return dst;
}

char* strchr(const char* str, int c)
{
    if (str == NULL)
        return NULL;

    char target = (char)c;

    while (*str != '\0')
    {
        if (*str == target)
            return (char*)str;

        str++;
    }

    return (target == '\0') ? (char*)str : NULL;
}

char* strrchr(const char* str, int c)
{
    const char* last = NULL;
    char target = (char)c;

    if (str == NULL)
        return NULL;

    while (*str != '\0')
    {
        if (*str == target)
            last = str;

        str++;
    }

    if (target == '\0')
        return (char*)str;

    return (char*)last;
}

char* strstr(const char* haystack, const char* needle)
{
    if (haystack == NULL || needle == NULL) return NULL;
    if (*needle == '\0') return (char*)haystack;
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p != '\0'; p++)
    {
        if (*p == *needle && strncmp(p, needle, nlen) == 0)
            return (char*)p;
    }
    return NULL;
}

unsigned long strtoul(const char* s, char** endptr, int base)
{
    if (s == NULL) return 0;
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '+' || *s == '-') { neg = (*s == '-'); s++; }
    if (base == 0) base = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10;
    if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    unsigned long v = 0;
    for (;; s++)
    {
        unsigned d;
        if (*s >= '0' && *s <= '9') d = (unsigned)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (unsigned)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (unsigned)(*s - 'A' + 10);
        else break;
        if (d >= (unsigned)base) break;
        v = v * (unsigned long)base + d;
    }
    if (endptr != NULL) *endptr = (char*)s;
    return neg ? (unsigned long)(-(int64_t)v) : v;
}

int str_starts_with(const char* str, const char* prefix)
{
    if (str == NULL || prefix == NULL)
        return 0;

    size_t prefix_length = strlen(prefix);

    if (strlen(str) < prefix_length)
        return 0;

    return strncmp(str, prefix, prefix_length) == 0;
}
