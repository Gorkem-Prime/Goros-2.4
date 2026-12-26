#include "kernel.h"

/* GOROS Çekirdek Yığın Yöneticisi (Heap) */

#define HEAP_SIZE        (64 * 1024 * 1024)
#define HEAP_MAGIC       0x474F5248U
#define HEAP_ALIGNMENT   16ULL

typedef struct heap_block
{
    size_t size;      /* Kullanılabilir veri boyutu */
    uint32_t magic;
    uint32_t free;    /* 1 = serbest, 0 = dolu */
} heap_block_t;

static uint8_t heap_arena[HEAP_SIZE] GOROS_ALIGNED(16);
static int heap_ready = 0;

static size_t heap_align_size(size_t size)
{
    size_t aligned = (size + (HEAP_ALIGNMENT - 1)) & ~(HEAP_ALIGNMENT - 1);
    return aligned < sizeof(heap_block_t) ? sizeof(heap_block_t) : aligned;
}

static heap_block_t* heap_first_block(void)
{
    return (heap_block_t*)heap_arena;
}

static int heap_block_valid(const heap_block_t* block)
{
    const uint8_t* ptr = (const uint8_t*)block;

    return ptr >= heap_arena &&
           ptr + sizeof(heap_block_t) <= heap_arena + HEAP_SIZE &&
           block->magic == HEAP_MAGIC;
}

static heap_block_t* heap_next_block(heap_block_t* block)
{
    uint8_t* next = (uint8_t*)block + sizeof(heap_block_t) + block->size;

    if (next + sizeof(heap_block_t) > heap_arena + HEAP_SIZE)
        return NULL;

    return (heap_block_t*)next;
}

/* Yığın yöneticisini başlat */

void heap_initialize(void)
{
    heap_block_t* first = heap_first_block();

    memset(heap_arena, 0, HEAP_SIZE);

    first->size = ((HEAP_SIZE - sizeof(heap_block_t)) & ~(HEAP_ALIGNMENT - 1));
    first->magic = HEAP_MAGIC;
    first->free = 1;

    heap_ready = 1;
}

/* Bellek ayır */

void* kmalloc(size_t size)
{
    if (!heap_ready || size == 0)
        return NULL;

    size_t required = heap_align_size(size);
    heap_block_t* block = heap_first_block();

    while (heap_block_valid(block))
    {
        if (block->free && block->size >= required)
        {
            if (block->size >= required + sizeof(heap_block_t) + HEAP_ALIGNMENT)
            {
                heap_block_t* split =
                    (heap_block_t*)((uint8_t*)block + sizeof(heap_block_t) + required);

                split->size = block->size - required - sizeof(heap_block_t);
                split->magic = HEAP_MAGIC;
                split->free = 1;

                block->size = required;
            }

            block->free = 0;
            return (void*)(block + 1);
        }

        block = heap_next_block(block);
    }

    return NULL;
}

/* Sıfırlanmış bellek ayır */

void* kcalloc(size_t count, size_t size)
{
    if (count != 0 && size > (size_t)-1 / count)
        return NULL;

    size_t total = count * size;
    void* memory = kmalloc(total);

    if (memory != NULL)
        memset(memory, 0, total);

    return memory;
}

/* Belleği serbest bırak ve komşu bloklarla birleştir */

void kfree(void* pointer)
{
    if (!heap_ready || pointer == NULL)
        return;

    if ((uint8_t*)pointer < heap_arena + sizeof(heap_block_t) ||
        (uint8_t*)pointer >= heap_arena + HEAP_SIZE)
        return;

    heap_block_t* block = ((heap_block_t*)pointer) - 1;

    if (!heap_block_valid(block) || block->free)
        return;

    block->free = 1;

    /* Sonraki bloğu birleştir */
    heap_block_t* next = heap_next_block(block);

    if (next != NULL && next->magic == HEAP_MAGIC && next->free)
        block->size += sizeof(heap_block_t) + next->size;

    /* Önceki bloğu birleştir */
    heap_block_t* current = heap_first_block();
    heap_block_t* previous = NULL;

    while (heap_block_valid(current) && current != block)
    {
        previous = current;
        current = heap_next_block(current);
    }

    if (previous != NULL && previous->free)
        previous->size += sizeof(heap_block_t) + block->size;
}

/* Boyut değiştir */

void* krealloc(void* pointer, size_t size)
{
    if (pointer == NULL)
        return kmalloc(size);

    if (size == 0)
    {
        kfree(pointer);
        return NULL;
    }

    heap_block_t* block = ((heap_block_t*)pointer) - 1;

    if (!heap_block_valid(block))
        return NULL;

    if (block->size >= size)
        return pointer;

    void* new_pointer = kmalloc(size);

    if (new_pointer == NULL)
        return NULL;

    memcpy(new_pointer, pointer, block->size);
    kfree(pointer);
    return new_pointer;
}

size_t heap_get_used_bytes(void)
{
    if (!heap_ready)
        return 0;

    size_t used = 0;
    heap_block_t* block = heap_first_block();

    while (heap_block_valid(block))
    {
        if (!block->free)
            used += block->size;

        block = heap_next_block(block);
    }

    return used;
}

size_t heap_get_total_bytes(void)
{
    return HEAP_SIZE;
}
