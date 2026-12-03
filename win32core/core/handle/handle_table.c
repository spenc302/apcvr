#include "handle_table.h"
#include <stdlib.h>
#include <string.h>

static void entry_destroy(handle_entry_t* e) {
    switch (e->type) {
        case HANDLE_TYPE_FILE: close(e->data.fd); break;
        case HANDLE_TYPE_MUTEX: pthread_mutex_destroy(&e->data.mutex.mutex); break;
        case HANDLE_TYPE_EVENT: close(e->data.event.futex); break;
        case HANDLE_TYPE_SEMAPHORE: close(e->data.semaphore.futex); break;
        case HANDLE_TYPE_TIMER: close(e->data.fd); break;
        case HANDLE_TYPE_MEMORY: munmap(e->data.memory.ptr, e->data.memory.size); break;
    }
}

int handle_table_init(handle_table_t* table) {
    table->entries = calloc(HANDLE_TABLE_INITIAL_SIZE, sizeof(handle_entry_t));
    if (!table->entries) return -1;
    table->capacity = HANDLE_TABLE_INITIAL_SIZE;
    table->count = 0;
    pthread_rwlock_init(&table->lock, NULL);
    atomic_init(&table->next_handle_id, 1);
    return 0;
}

int handle_create(handle_table_t* table, handle_type_t type, void* data, const char* name, int* out_handle) {
    pthread_rwlock_wrlock(&table->lock);
    
    // Expand if needed
    if (table->count >= table->capacity) {
        size_t new_cap = table->capacity * 2;
        if (new_cap > HANDLE_TABLE_MAX_SIZE) new_cap = HANDLE_TABLE_MAX_SIZE;
        handle_entry_t* new_entries = realloc(table->entries, new_cap * sizeof(handle_entry_t));
        if (!new_entries) { pthread_rwlock_unlock(&table->lock); return -1; }
        memset(new_entries + table->capacity, 0, (new_cap - table->capacity) * sizeof(handle_entry_t));
        table->entries = new_entries;
        table->capacity = new_cap;
    }
    
    // Find free slot
    int idx = -1;
    for (size_t i = 0; i < table->capacity; i++) {
        if (atomic_load(&table->entries[i].refcount) == 0) { idx = i; break; }
    }
    if (idx < 0) { pthread_rwlock_unlock(&table->lock); return -1; }
    
    handle_entry_t* e = &table->entries[idx];
    atomic_store(&e->refcount, 1);
    e->type = type;
    e->handle_id = atomic_fetch_add(&table->next_handle_id, 1);
    if (data) memcpy(&e->data, data, sizeof(e->data));
    if (name) strncpy(e->name, name, sizeof(e->name)-1);
    
    table->count++;
    *out_handle = idx;
    pthread_rwlock_unlock(&table->lock);
    return 0;
}

handle_entry_t* handle_get(handle_table_t* table, int handle) {
    if (handle < 0 || handle >= (int)table->capacity) return NULL;
    pthread_rwlock_rdlock(&table->lock);
    handle_entry_t* e = &table->entries[handle];
    if (atomic_load(&e->refcount) == 0) { pthread_rwlock_unlock(&table->lock); return NULL; }
    atomic_fetch_add(&e->refcount, 1);
    pthread_rwlock_unlock(&table->lock);
    return e;
}

void handle_release(handle_table_t* table, int handle) {
    if (handle < 0 || handle >= (int)table->capacity) return;
    pthread_rwlock_wrlock(&table->lock);
    handle_entry_t* e = &table->entries[handle];
    if (atomic_fetch_sub(&e->refcount, 1) == 1) {
        entry_destroy(e);
        memset(e, 0, sizeof(handle_entry_t));
        table->count--;
    }
    pthread_rwlock_unlock(&table->lock);
}

int handle_duplicate(handle_table_t* table, int src_handle, int* out_handle) {
    handle_entry_t* e = handle_get(table, src_handle);
    if (!e) return -1;
    int rc = handle_create(table, e->type, &e->data, e->name, out_handle);
    handle_release(table, src_handle);
    return rc;
}

handle_type_t handle_get_type(handle_table_t* table, int handle) {
    if (handle < 0 || handle >= (int)table->capacity) return 0;
    pthread_rwlock_rdlock(&table->lock);
    handle_type_t t = table->entries[handle].type;
    pthread_rwlock_unlock(&table->lock);
    return t;
}