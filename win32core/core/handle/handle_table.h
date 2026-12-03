#pragma once
#include <stdint.h>
#include <pthread.h>
#include <stdatomic.h>

#define HANDLE_TABLE_INITIAL_SIZE 256
#define HANDLE_TABLE_MAX_SIZE     65536

typedef enum {
    HANDLE_TYPE_FILE        = 1,
    HANDLE_TYPE_MEMORY      = 2,
    HANDLE_TYPE_THREAD      = 3,
    HANDLE_TYPE_EVENT       = 4,
    HANDLE_TYPE_MUTEX       = 5,
    HANDLE_TYPE_SEMAPHORE   = 6,
    HANDLE_TYPE_TIMER       = 7,
    HANDLE_TYPE_PROCESS     = 8,
    HANDLE_TYPE_TOKEN       = 9,
    HANDLE_TYPE_KEY         = 10,
    HANDLE_TYPE_SOCKET      = 11,
    HANDLE_TYPE_DXGI_SWAPCHAIN = 12,
    HANDLE_TYPE_D3D11_DEVICE   = 13,
    HANDLE_TYPE_D3D11_RESOURCE = 14,
} handle_type_t;

typedef struct handle_entry {
    atomic_int refcount;
    handle_type_t type;
    uint64_t     handle_id;
    union {
        int        fd;
        void*      ptr;
        struct { int fd; uint64_t offset; size_t size; } memory;
        struct { int futex; int state; int manual_reset; } event;
        struct { pthread_mutex_t mutex; int recursive; pthread_t owner; int count; } mutex;
        struct { int futex; int count; int max_count; } semaphore;
        void* opaque;
    } data;
    char name[64];
} handle_entry_t;

typedef struct {
    handle_entry_t* entries;
    size_t capacity;
    size_t count;
    pthread_rwlock_t lock;
    atomic_uint64_t next_handle_id;
} handle_table_t;

int handle_table_init(handle_table_t* table);
int handle_create(handle_table_t* table, handle_type_t type, void* data, const char* name, int* out_handle);
handle_entry_t* handle_get(handle_table_t* table, int handle);
void handle_release(handle_table_t* table, int handle);
int handle_duplicate(handle_table_t* table, int src_handle, int* out_handle);
handle_type_t handle_get_type(handle_table_t* table, int handle);