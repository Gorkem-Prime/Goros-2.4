#include "kernel.h"
#include "ipc.h"

/* GOROS IPC: Mesaj Kuyruklari ve Paylasimli Bellek (Shared Memory) */

typedef struct
{
    int           in_use;
    char          name[IPC_NAME_MAX];
    ipc_message_t ring[IPC_QUEUE_CAPACITY];
    uint32_t      head;
    uint32_t      tail;
    uint32_t      count;
} ipc_queue_t;

typedef struct
{
    int      in_use;
    char     name[IPC_NAME_MAX];
    size_t   size;
    uint32_t page_count;
    uint64_t phys_base;
    void*    virt_base;
    uint32_t ref_count;
} ipc_shm_segment_t;

static ipc_queue_t       queues[IPC_MAX_QUEUES];
static ipc_shm_segment_t shm_segments[IPC_MAX_SHM];
static int               wm_queue_id = -1;
static uint64_t          total_sent = 0;
static uint64_t          total_received = 0;
static uint64_t          total_shm_bytes = 0;

static uint64_t ipc_lock(void)
{
    uint64_t flags = read_rflags();
    cli();
    return flags;
}

static void ipc_unlock(uint64_t flags)
{
    if (flags & (1ULL << 9))
        sti();
}

void ipc_initialize(void)
{
    memset(queues, 0, sizeof(queues));
    memset(shm_segments, 0, sizeof(shm_segments));
    total_sent = 0;
    total_received = 0;
    total_shm_bytes = 0;

    /* Masaustu Yoneticisi (Window Manager) varsayilan kuyrugu */
    wm_queue_id = ipc_queue_create(IPC_QUEUE_WM_NAME);
    log_info("IPC: mesaj kuyruklari (%u) ve paylasimli bellek (%u) hazir (WM queue=%d)",
             IPC_MAX_QUEUES, IPC_MAX_SHM, wm_queue_id);
}

int ipc_queue_create(const char* name)
{
    if (name == NULL || name[0] == '\0')
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();

    /* Zaten varsa mevcut ID'yi dondur */
    for (int i = 0; i < IPC_MAX_QUEUES; i++)
    {
        if (queues[i].in_use && strcmp(queues[i].name, name) == 0)
        {
            ipc_unlock(flags);
            return i;
        }
    }

    for (int i = 0; i < IPC_MAX_QUEUES; i++)
    {
        if (!queues[i].in_use)
        {
            memset(&queues[i], 0, sizeof(queues[i]));
            queues[i].in_use = 1;
            strncpy(queues[i].name, name, IPC_NAME_MAX - 1);
            ipc_unlock(flags);
            return i;
        }
    }

    ipc_unlock(flags);
    return GOROS_ERR_FULL;
}

int ipc_queue_find(const char* name)
{
    if (name == NULL)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    for (int i = 0; i < IPC_MAX_QUEUES; i++)
    {
        if (queues[i].in_use && strcmp(queues[i].name, name) == 0)
        {
            ipc_unlock(flags);
            return i;
        }
    }
    ipc_unlock(flags);
    return GOROS_ERR_NOT_FOUND;
}

int ipc_queue_destroy(int queue_id)
{
    if (queue_id < 0 || queue_id >= IPC_MAX_QUEUES)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    if (!queues[queue_id].in_use)
    {
        ipc_unlock(flags);
        return GOROS_ERR_NOT_FOUND;
    }

    memset(&queues[queue_id], 0, sizeof(queues[queue_id]));
    ipc_unlock(flags);
    return GOROS_OK;
}

int ipc_queue_send(int queue_id, const ipc_message_t* msg)
{
    if (queue_id < 0 || queue_id >= IPC_MAX_QUEUES || msg == NULL)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    ipc_queue_t* q = &queues[queue_id];
    if (!q->in_use)
    {
        ipc_unlock(flags);
        return GOROS_ERR_NOT_FOUND;
    }

    if (q->count >= IPC_QUEUE_CAPACITY)
    {
        ipc_unlock(flags);
        return GOROS_ERR_FULL;
    }

    ipc_message_t copy = *msg;
    if (copy.payload_len > IPC_MSG_PAYLOAD_MAX)
        copy.payload_len = IPC_MSG_PAYLOAD_MAX;

    if (copy.sender_pid == 0)
    {
        process_t* cur = process_get_current();
        if (cur != NULL)
            copy.sender_pid = cur->pid;
    }
    copy.timestamp_ms = scheduler_get_ticks();

    q->ring[q->tail] = copy;
    q->tail = (q->tail + 1) % IPC_QUEUE_CAPACITY;
    q->count++;
    total_sent++;

    ipc_unlock(flags);
    return GOROS_OK;
}

int ipc_queue_recv(int queue_id, ipc_message_t* out_msg)
{
    if (queue_id < 0 || queue_id >= IPC_MAX_QUEUES || out_msg == NULL)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    ipc_queue_t* q = &queues[queue_id];
    if (!q->in_use)
    {
        ipc_unlock(flags);
        return GOROS_ERR_NOT_FOUND;
    }

    if (q->count == 0)
    {
        ipc_unlock(flags);
        return GOROS_ERR_BUSY;
    }

    *out_msg = q->ring[q->head];
    q->head = (q->head + 1) % IPC_QUEUE_CAPACITY;
    q->count--;
    total_received++;

    ipc_unlock(flags);
    return GOROS_OK;
}

int ipc_queue_recv_timeout(int queue_id, ipc_message_t* out_msg, uint64_t timeout_ms)
{
    uint64_t start = scheduler_get_ticks();

    for (;;)
    {
        int rc = ipc_queue_recv(queue_id, out_msg);
        if (rc != GOROS_ERR_BUSY)
            return rc;

        if (timeout_ms == 0 || (scheduler_get_ticks() - start) >= timeout_ms)
            return GOROS_ERR_TIMEOUT;

        thread_sleep(1);
    }
}

int ipc_queue_pending(int queue_id)
{
    if (queue_id < 0 || queue_id >= IPC_MAX_QUEUES)
        return 0;

    uint64_t flags = ipc_lock();
    int count = queues[queue_id].in_use ? (int)queues[queue_id].count : 0;
    ipc_unlock(flags);
    return count;
}

/* Window Manager yardimcilari */

int ipc_wm_get_queue(void)
{
    return wm_queue_id;
}

int ipc_wm_post(uint32_t type, uint64_t window_id, uint64_t a1, uint64_t a2,
                const void* payload, uint32_t payload_len)
{
    if (wm_queue_id < 0)
        return GOROS_ERR_NOT_FOUND;

    ipc_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = type;
    msg.arg0 = window_id;
    msg.arg1 = a1;
    msg.arg2 = a2;
    if (payload != NULL && payload_len > 0)
    {
        uint32_t n = (payload_len > IPC_MSG_PAYLOAD_MAX) ? IPC_MSG_PAYLOAD_MAX : payload_len;
        memcpy(msg.payload, payload, n);
        msg.payload_len = n;
    }

    return ipc_queue_send(wm_queue_id, &msg);
}

int ipc_wm_poll(ipc_message_t* out_msg)
{
    if (wm_queue_id < 0)
        return GOROS_ERR_NOT_FOUND;

    return ipc_queue_recv(wm_queue_id, out_msg);
}

/* Paylasimli Bellek (Shared Memory) */

int ipc_shm_create(const char* name, size_t size)
{
    if (name == NULL || name[0] == '\0' || size == 0)
        return GOROS_ERR_INVALID;

    size_t aligned = GOROS_ALIGN_UP(size, PAGE_SIZE);
    uint32_t pages = (uint32_t)(aligned / PAGE_SIZE);
    if (pages > IPC_SHM_MAX_PAGES)
        return GOROS_ERR_NOMEM;

    uint64_t flags = ipc_lock();

    for (int i = 0; i < IPC_MAX_SHM; i++)
    {
        if (shm_segments[i].in_use && strcmp(shm_segments[i].name, name) == 0)
        {
            ipc_unlock(flags);
            return i;
        }
    }

    int slot = -1;
    for (int i = 0; i < IPC_MAX_SHM; i++)
    {
        if (!shm_segments[i].in_use)
        {
            slot = i;
            break;
        }
    }
    ipc_unlock(flags);

    if (slot < 0)
        return GOROS_ERR_FULL;

    /* Bitisik cekirdek yigin (heap) uzerinden sayfa hizali bellek ayir */
    void* mem = kmalloc(aligned + PAGE_SIZE);
    if (mem == NULL)
        return GOROS_ERR_NOMEM;

    uint64_t aligned_addr = GOROS_ALIGN_UP((uint64_t)(uintptr_t)mem, PAGE_SIZE);
    memset((void*)(uintptr_t)aligned_addr, 0, aligned);

    flags = ipc_lock();
    shm_segments[slot].in_use = 1;
    strncpy(shm_segments[slot].name, name, IPC_NAME_MAX - 1);
    shm_segments[slot].size = size;
    shm_segments[slot].page_count = pages;
    shm_segments[slot].phys_base = aligned_addr;
    shm_segments[slot].virt_base = (void*)(uintptr_t)aligned_addr;
    shm_segments[slot].ref_count = 0;
    total_shm_bytes += aligned;
    ipc_unlock(flags);

    return slot;
}

int ipc_shm_find(const char* name)
{
    if (name == NULL)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    for (int i = 0; i < IPC_MAX_SHM; i++)
    {
        if (shm_segments[i].in_use && strcmp(shm_segments[i].name, name) == 0)
        {
            ipc_unlock(flags);
            return i;
        }
    }
    ipc_unlock(flags);
    return GOROS_ERR_NOT_FOUND;
}

void* ipc_shm_attach(int shm_id, size_t* out_size)
{
    if (shm_id < 0 || shm_id >= IPC_MAX_SHM)
        return NULL;

    uint64_t flags = ipc_lock();
    if (!shm_segments[shm_id].in_use)
    {
        ipc_unlock(flags);
        return NULL;
    }

    shm_segments[shm_id].ref_count++;
    if (out_size != NULL)
        *out_size = shm_segments[shm_id].size;
    void* ptr = shm_segments[shm_id].virt_base;
    ipc_unlock(flags);
    return ptr;
}

int ipc_shm_detach(int shm_id)
{
    if (shm_id < 0 || shm_id >= IPC_MAX_SHM)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    if (!shm_segments[shm_id].in_use)
    {
        ipc_unlock(flags);
        return GOROS_ERR_NOT_FOUND;
    }

    if (shm_segments[shm_id].ref_count > 0)
        shm_segments[shm_id].ref_count--;
    ipc_unlock(flags);
    return GOROS_OK;
}

int ipc_shm_destroy(int shm_id)
{
    if (shm_id < 0 || shm_id >= IPC_MAX_SHM)
        return GOROS_ERR_INVALID;

    uint64_t flags = ipc_lock();
    if (!shm_segments[shm_id].in_use)
    {
        ipc_unlock(flags);
        return GOROS_ERR_NOT_FOUND;
    }

    if (shm_segments[shm_id].ref_count > 0)
    {
        ipc_unlock(flags);
        return GOROS_ERR_BUSY;
    }

    size_t freed_bytes = (size_t)shm_segments[shm_id].page_count * PAGE_SIZE;
    if (total_shm_bytes >= freed_bytes)
        total_shm_bytes -= freed_bytes;
    memset(&shm_segments[shm_id], 0, sizeof(shm_segments[shm_id]));
    ipc_unlock(flags);
    return GOROS_OK;
}

uint64_t ipc_shm_phys_addr(int shm_id)
{
    if (shm_id < 0 || shm_id >= IPC_MAX_SHM)
        return 0;

    return shm_segments[shm_id].in_use ? shm_segments[shm_id].phys_base : 0;
}

void ipc_get_stats(ipc_stats_t* out_stats)
{
    if (out_stats == NULL)
        return;

    uint64_t flags = ipc_lock();
    memset(out_stats, 0, sizeof(*out_stats));

    for (int i = 0; i < IPC_MAX_QUEUES; i++)
        if (queues[i].in_use) out_stats->active_queues++;

    for (int i = 0; i < IPC_MAX_SHM; i++)
        if (shm_segments[i].in_use) out_stats->active_shm++;

    out_stats->messages_sent = total_sent;
    out_stats->messages_received = total_received;
    out_stats->shm_bytes_allocated = total_shm_bytes;
    ipc_unlock(flags);
}
