#include <pthread.h>
#include <stdlib.h>

#define TLS_SLOTS 64

static pthread_key_t tls_key;
static int tls_initialized = 0;

typedef struct {
    void* slots[TLS_SLOTS];
} tls_data_t;

void tls_process_init() {
    if (!tls_initialized) {
        pthread_key_create(&tls_key, free);
        tls_initialized = 1;
    }
}

void tls_thread_init() {
    if (!tls_initialized) tls_process_init();
    tls_data_t* data = calloc(1, sizeof(tls_data_t));
    pthread_setspecific(tls_key, data);
}

void tls_thread_cleanup() {
    tls_data_t* data = pthread_getspecific(tls_key);
    if (data) free(data);
    pthread_setspecific(tls_key, NULL);
}

LPVOID TlsGetValue(DWORD dwTlsIndex) {
    if (dwTlsIndex >= TLS_SLOTS) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    tls_data_t* data = pthread_getspecific(tls_key);
    return data ? data->slots[dwTlsIndex] : NULL;
}

BOOL TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue) {
    if (dwTlsIndex >= TLS_SLOTS) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    tls_data_t* data = pthread_getspecific(tls_key);
    if (!data) { data = calloc(1, sizeof(tls_data_t)); pthread_setspecific(tls_key, data); }
    data->slots[dwTlsIndex] = lpTlsValue;
    return TRUE;
}

DWORD TlsAlloc(void) {
    // Simplified: static allocation
    static int next_slot = 0;
    if (next_slot >= TLS_SLOTS) { SetLastError(ERROR_NO_MORE_ITEMS); return TLS_OUT_OF_INDEXES; }
    return next_slot++;
}

BOOL TlsFree(DWORD dwTlsIndex) {
    // Not really freeable in this simple impl
    return TRUE;
}