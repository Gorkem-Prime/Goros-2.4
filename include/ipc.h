#ifndef GOROS_IPC_H
#define GOROS_IPC_H

#include "types.h"

/* GOROS IPC: Mesaj Kuyruklari ve Paylasimli Bellek (Shared Memory) */

#define IPC_MAX_QUEUES      32
#define IPC_QUEUE_CAPACITY  32
#define IPC_MSG_PAYLOAD_MAX 64
#define IPC_NAME_MAX        32

#define IPC_MAX_SHM         16
#define IPC_SHM_MAX_PAGES   64

/* Window Manager standart mesaj tipleri */
#define IPC_QUEUE_WM_NAME   "wm"

typedef enum
{
    IPC_MSG_NONE = 0,
    IPC_MSG_PING,
    IPC_MSG_PONG,
    IPC_MSG_USER,
    IPC_MSG_WM_CREATE,
    IPC_MSG_WM_CLOSE,
    IPC_MSG_WM_INVALIDATE,
    IPC_MSG_WM_SET_TITLE,
    IPC_MSG_WM_KEY,
    IPC_MSG_WM_MOUSE,
    IPC_MSG_WM_RESIZE,
    IPC_MSG_WM_FRAME
} ipc_msg_type_t;

typedef struct
{
    uint32_t sender_pid;
    uint32_t target_pid;
    uint32_t type;
    uint32_t flags;
    uint64_t arg0;
    uint64_t arg1;
    uint64_t arg2;
    uint64_t arg3;
    uint32_t payload_len;
    uint8_t  payload[IPC_MSG_PAYLOAD_MAX];
    uint64_t timestamp_ms;
} ipc_message_t;

typedef struct
{
    uint32_t active_queues;
    uint32_t active_shm;
    uint64_t messages_sent;
    uint64_t messages_received;
    uint64_t shm_bytes_allocated;
} ipc_stats_t;

void ipc_initialize(void);

/* Mesaj kuyrugu API */
int ipc_queue_create(const char* name);
int ipc_queue_find(const char* name);
int ipc_queue_destroy(int queue_id);
int ipc_queue_send(int queue_id, const ipc_message_t* msg);
int ipc_queue_recv(int queue_id, ipc_message_t* out_msg);
int ipc_queue_recv_timeout(int queue_id, ipc_message_t* out_msg, uint64_t timeout_ms);
int ipc_queue_pending(int queue_id);

/* Window Manager yardimci fonksiyonlari */
int ipc_wm_get_queue(void);
int ipc_wm_post(uint32_t type, uint64_t window_id, uint64_t a1, uint64_t a2,
                const void* payload, uint32_t payload_len);
int ipc_wm_poll(ipc_message_t* out_msg);

/* Paylasimli bellek (Shared Memory) API */
int   ipc_shm_create(const char* name, size_t size);
int   ipc_shm_find(const char* name);
void* ipc_shm_attach(int shm_id, size_t* out_size);
int   ipc_shm_detach(int shm_id);
int   ipc_shm_destroy(int shm_id);
uint64_t ipc_shm_phys_addr(int shm_id);

/* Istatistikler */
void ipc_get_stats(ipc_stats_t* out_stats);

#endif /* GOROS_IPC_H */
