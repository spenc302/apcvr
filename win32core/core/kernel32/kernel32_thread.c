#include <windows.h>
#include <pthread.h>
#include <sched.h>
#include "../../ntdll/ntdll_syscalls.h"
#include "../../handle/handle_table.h"

extern handle_table_t g_handle_table;

typedef struct {
    LPTHREAD_START_ROUTINE start_routine;
    LPVOID parameter;
    DWORD thread_id;
} thread_wrapper_arg_t;

static void* thread_wrapper(void* arg) {
    thread_wrapper_arg_t* wrapper = (thread_wrapper_arg_t*)arg;
    LPTHREAD_START_ROUTINE routine = wrapper->start_routine;
    LPVOID param = wrapper->parameter;
    free(wrapper);
    
    // Set up TLS for this thread
    tls_thread_init();
    
    DWORD result = routine(param);
    tls_thread_cleanup();
    return (void*)(uintptr_t)result;
}

HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES lpThreadAttributes,
                           SIZE_T dwStackSize,
                           LPTHREAD_START_ROUTINE lpStartAddress,
                           LPVOID lpParameter,
                           DWORD dwCreationFlags,
                           LPDWORD lpThreadId) {
    
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (dwStackSize > 0) pthread_attr_setstacksize(&attr, dwStackSize);
    if (dwCreationFlags & STACK_SIZE_PARAM_IS_A_RESERVATION) {
        // Not directly supported
    }
    
    thread_wrapper_arg_t* wrapper = malloc(sizeof(thread_wrapper_arg_t));
    wrapper->start_routine = lpStartAddress;
    wrapper->parameter = lpParameter;
    
    pthread_t pthread;
    int rc = pthread_create(&pthread, &attr, thread_wrapper, wrapper);
    pthread_attr_destroy(&attr);
    
    if (rc != 0) {
        free(wrapper);
        SetLastError(rc);
        return NULL;
    }
    
    // Get thread ID
    pid_t tid = syscall0(__NR_gettid);
    if (lpThreadId) *lpThreadId = tid;
    wrapper->thread_id = tid;
    
    // Create handle
    int handle;
    handle_entry_t entry = {0};
    entry.type = HANDLE_TYPE_THREAD;
    entry.data.ptr = (void*)(uintptr_t)pthread;
    snprintf(entry.name, sizeof(entry.name), "Thread:%d", tid);
    handle_create(&g_handle_table, HANDLE_TYPE_THREAD, &entry, entry.name, &handle);
    
    if (dwCreationFlags & CREATE_SUSPENDED) {
        // Not implemented - would need to suspend via signals
    }
    
    return (HANDLE)(uintptr_t)(handle + 4);
}

DWORD WINAPI GetCurrentThreadId(void) {
    return (DWORD)syscall0(__NR_gettid);
}

HANDLE WINAPI GetCurrentThread(void) {
    return (HANDLE)-2; // Pseudo-handle
}

DWORD WINAPI GetThreadId(HANDLE hThread) {
    if (hThread == (HANDLE)-2) return GetCurrentThreadId();
    handle_entry_t* e = handle_get(&g_handle_table, (int)(uintptr_t)hThread - 4);
    if (!e || e->type != HANDLE_TYPE_THREAD) { SetLastError(ERROR_INVALID_HANDLE); return 0; }
    // Extract from handle data (simplified)
    handle_release(&g_handle_table, (int)(uintptr_t)hThread - 4);
    return 0; // Would need to store TID in handle
}

BOOL WINAPI SetThreadPriority(HANDLE hThread, int nPriority) {
    // Map Win32 priority to nice value
    int nice = 0;
    if (nPriority == THREAD_PRIORITY_HIGHEST) nice = -10;
    else if (nPriority == THREAD_PRIORITY_ABOVE_NORMAL) nice = -5;
    else if (nPriority == THREAD_PRIORITY_NORMAL) nice = 0;
    else if (nPriority == THREAD_PRIORITY_BELOW_NORMAL) nice = 5;
    else if (nPriority == THREAD_PRIORITY_LOWEST) nice = 10;
    else if (nPriority == THREAD_PRIORITY_IDLE) nice = 15;
    else if (nPriority == THREAD_PRIORITY_TIME_CRITICAL) nice = -15;
    
    int rc = setpriority(PRIO_PROCESS, 0, nice);
    return rc == 0;
}

BOOL WINAPI SwitchToThread(void) {
    sched_yield();
    return TRUE;
}

void WINAPI Sleep(DWORD dwMilliseconds) {
    struct timespec ts = {
        .tv_sec = dwMilliseconds / 1000,
        .tv_nsec = (dwMilliseconds % 1000) * 1000000
    };
    nanosleep(&ts, NULL);
}

DWORD WINAPI SleepEx(DWORD dwMilliseconds, BOOL bAlertable) {
    Sleep(dwMilliseconds);
    return 0; // No APC support
}

DWORD WINAPI WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds) {
    if (hHandle == INVALID_HANDLE_VALUE || hHandle == NULL) {
        SetLastError(ERROR_INVALID_HANDLE);
        return WAIT_FAILED;
    }
    
    int handle = (int)(uintptr_t)hHandle - 4;
    handle_entry_t* e = handle_get(&g_handle_table, handle);
    if (!e) { SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
    
    DWORD result = WAIT_TIMEOUT;
    
    switch (e->type) {
        case HANDLE_TYPE_THREAD: {
            pthread_t pthread = (pthread_t)e->data.ptr;
            if (dwMilliseconds == INFINITE) {
                pthread_join(pthread, NULL);
                result = WAIT_OBJECT_0;
            } else {
                // Timed join not directly supported
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += dwMilliseconds / 1000;
                ts.tv_nsec += (dwMilliseconds % 1000) * 1000000;
                if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
                int rc = pthread_timedjoin_np(pthread, NULL, &ts);
                result = (rc == 0) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
            }
            break;
        }
        case HANDLE_TYPE_EVENT: {
            int futex = e->data.event.futex;
            int* state = &e->data.event.state;
            if (dwMilliseconds == INFINITE) {
                while (__atomic_load_n(state, __ATOMIC_ACQUIRE) == 0) {
                    syscall4(__NR_futex, (long)state, FUTEX_WAIT, 0, 0);
                }
                if (!e->data.event.manual_reset) {
                    __atomic_store_n(state, 0, __ATOMIC_RELEASE);
                }
                result = WAIT_OBJECT_0;
            } else {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += dwMilliseconds / 1000;
                ts.tv_nsec += (dwMilliseconds % 1000) * 1000000;
                if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
                while (__atomic_load_n(state, __ATOMIC_ACQUIRE) == 0) {
                    long rc = syscall6(__NR_futex, (long)state, FUTEX_WAIT_BITSET, 0, (long)&ts, 0, 0xFFFFFFFF);
                    if (rc < 0 && errno == ETIMEDOUT) { result = WAIT_TIMEOUT; break; }
                }
                if (result != WAIT_TIMEOUT) {
                    if (!e->data.event.manual_reset) __atomic_store_n(state, 0, __ATOMIC_RELEASE);
                    result = WAIT_OBJECT_0;
                }
            }
            break;
        }
        case HANDLE_TYPE_MUTEX: {
            pthread_mutex_t* mutex = &e->data.mutex.mutex;
            if (dwMilliseconds == INFINITE) {
                pthread_mutex_lock(mutex);
                result = WAIT_OBJECT_0;
            } else {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += dwMilliseconds / 1000;
                ts.tv_nsec += (dwMilliseconds % 1000) * 1000000;
                if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
                int rc = pthread_mutex_timedlock(mutex, &ts);
                result = (rc == 0) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
            }
            break;
        }
        case HANDLE_TYPE_SEMAPHORE: {
            int futex = e->data.semaphore.futex;
            int* count = &e->data.semaphore.count;
            if (dwMilliseconds == INFINITE) {
                while (1) {
                    int old = __atomic_load_n(count, __ATOMIC_ACQUIRE);
                    if (old > 0 && __atomic_compare_exchange_n(count, &old, old - 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                        result = WAIT_OBJECT_0;
                        break;
                    }
                    syscall4(__NR_futex, (long)count, FUTEX_WAIT, old, 0);
                }
            } else {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += dwMilliseconds / 1000;
                ts.tv_nsec += (dwMilliseconds % 1000) * 1000000;
                if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
                while (1) {
                    int old = __atomic_load_n(count, __ATOMIC_ACQUIRE);
                    if (old > 0 && __atomic_compare_exchange_n(count, &old, old - 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                        result = WAIT_OBJECT_0;
                        break;
                    }
                    long rc = syscall6(__NR_futex, (long)count, FUTEX_WAIT_BITSET, old, (long)&ts, 0, 0xFFFFFFFF);
                    if (rc < 0 && errno == ETIMEDOUT) { result = WAIT_TIMEOUT; break; }
                }
            }
            break;
        }
        default:
            result = WAIT_FAILED;
    }
    
    handle_release(&g_handle_table, handle);
    return result;
}

DWORD WINAPI WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds) {
    // Simplified: sequential wait
    if (bWaitAll) {
        for (DWORD i = 0; i < nCount; i++) {
            DWORD rc = WaitForSingleObject(lpHandles[i], dwMilliseconds);
            if (rc != WAIT_OBJECT_0) return rc;
        }
        return WAIT_OBJECT_0;
    } else {
        // Wait for any - not efficiently implemented
        for (DWORD i = 0; i < nCount; i++) {
            DWORD rc = WaitForSingleObject(lpHandles[i], 0);
            if (rc == WAIT_OBJECT_0) return WAIT_OBJECT_0 + i;
        }
        return WAIT_TIMEOUT;
    }
}