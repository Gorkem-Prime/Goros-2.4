#include "../user_syscall.h"

/* GOROS Minimal C Kutuphanesi (Freestanding Libc Yardimcilari)
 *
 * Dis Newlib/Musl kutuphanesi baglanmadan once temel bellek (malloc/free)
 * ve metin (memcpy/memset/strlen/strcmp) fonksiyonlarini saglar.
 */

extern void* _sbrk(int64_t incr);

typedef struct block_hdr
{
    size_t size;
    struct block_hdr* next;
    int free;
} block_hdr_t;

static block_hdr_t* heap_head = NULL;

void* goros_malloc(size_t size)
{
    if (size == 0)
        return NULL;

    size = (size + 15U) & ~15U;

    block_hdr_t* cur = heap_head;
    while (cur != NULL)
    {
        if (cur->free && cur->size >= size)
        {
            cur->free = 0;
            return (void*)(cur + 1);
        }
        if (cur->next == NULL)
            break;
        cur = cur->next;
    }

    size_t total = sizeof(block_hdr_t) + size;
    void* raw = _sbrk((int64_t)total);
    if (raw == (void*)-1)
        return NULL;

    block_hdr_t* hdr = (block_hdr_t*)raw;
    hdr->size = size;
    hdr->next = NULL;
    hdr->free = 0;

    if (heap_head == NULL)
        heap_head = hdr;
    else if (cur != NULL)
        cur->next = hdr;

    return (void*)(hdr + 1);
}

void goros_free(void* ptr)
{
    if (ptr == NULL)
        return;

    block_hdr_t* hdr = ((block_hdr_t*)ptr) - 1;
    hdr->free = 1;
}

void* goros_calloc(size_t count, size_t size)
{
    size_t total = count * size;
    void* p = goros_malloc(total);
    if (p != NULL)
    {
        uint8_t* b = (uint8_t*)p;
        for (size_t i = 0; i < total; i++) b[i] = 0;
    }
    return p;
}

void* goros_memset(void* dst, int val, size_t n)
{
    uint8_t* d = (uint8_t*)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)val;
    return dst;
}

void* goros_memcpy(void* dst, const void* src, size_t n)
{
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

int goros_strcmp(const char* a, const char* b)
{
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
