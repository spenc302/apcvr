#include <windows.h>
#include <pthread.h>
#include "../../ntdll/ntdll_syscalls.h"
#include "../../handle/handle_table.h"

extern handle_table_t g_handle_table;

// Critical Section
void WINAPI InitializeCriticalSection(LPCRITICAL_SECTION lpCriticalSection) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&lpCriticalSection->DebugInfo, &attr);
    pthread_mutexattr_destroy(&attr);
    lpCriticalSection->LockCount = -1;
    lpCriticalSection->RecursionCount = 0;
    lpCriticalSection->OwningThread = NULL;
    lpCriticalSection->LockSemaphore = NULL;
}

void WINAPI InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION lpCriticalSection, DWORD dwSpinCount) {
    InitializeCriticalSection(lpCriticalSection);
}

void WINAPI DeleteCriticalSection(LPCRITICAL_SECTION lpCriticalSection) {
    pthread_mutex_destroy(&lpCriticalSection->DebugInfo);
}

void WINAPI EnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection) {
    pthread_mutex_lock(&lpCriticalSection->DebugInfo);
    lpCriticalSection->OwningThread = GetCurrentThread();
    lpCriticalSection->RecursionCount++;
}

BOOL WINAPI TryEnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection) {
    int rc = pthread_mutex_trylock(&lpCriticalSection->DebugInfo);
    if (rc == 0) {
        lpCriticalSection->OwningThread = GetCurrentThread();
        lpCriticalSection->RecursionCount++;
        return TRUE;
    }
    return FALSE;
}

void WINAPI LeaveCriticalSection(LPCRITICAL_SECTION lpCriticalSection) {
    lpCriticalSection->RecursionCount--;
    if (lpCriticalSection->RecursionCount == 0) {
        lpCriticalSection->OwningThread = NULL;
    }
    pthread_mutex_unlock(&lpCriticalSection->DebugInfo);
}

// Event
HANDLE WINAPI CreateEventW(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset,
                           BOOL bInitialState, LPCWSTR lpName) {
    int futex_fd = syscall2(__NR_eventfd2, 0, EFD_CLOEXEC | EFD_SEMAPHORE);
    if (futex_fd < 0) { SetLastError(-futex_fd); return NULL; }
    
    int handle;
    handle_entry_t entry = {0};
    entry.type = HANDLE_TYPE_EVENT;
    entry.data.event.futex = futex_fd;
    entry.data.event.state = bInitialState ? 1 : 0;
    entry.data.event.manual_reset = bManualReset;
    if (lpName) wcstombs(entry.name, lpName, sizeof(entry.name)-1);
    else snprintf(entry.name, sizeof(entry.name), "Event:%d", futex_fd);
    
    handle_create(&g_handle_table, HANDLE_TYPE_EVENT, &entry, entry.name, &handle);
    return (HANDLE)(uintptr_t)(handle + 4);
}

BOOL WINAPI SetEvent(HANDLE hEvent) {
    int handle = (int)(uintptr_t)hEvent - 4;
    handle_entry_t* e = handle_get(&g_handle_table, handle);
    if (!e || e->type != HANDLE_TYPE_EVENT) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    
    __atomic_store_n(&e->data.event.state, 1, __ATOMIC_RELEASE);
    syscall4(__NR_futex, (long)&e->data.event.state, FUTEX_WAKE, INT_MAX, 0);
    
    handle_release(&g_handle_table, handle);
    return TRUE;
}

BOOL WINAPI ResetEvent(HANDLE hEvent) {
    int handle = (int)(uintptr_t)hEvent - 4;
    handle_entry_t* e = handle_get(&g_handle_table, handle);
    if (!e || e->type != HANDLE_TYPE_EVENT) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    
    __atomic_store_n(&e->data.event.state, 0, __ATOMIC_RELEASE);
    handle_release(&g_handle_table, handle);
    return TRUE;
}

// Mutex
HANDLE WINAPI CreateMutexW(LPSECURITY_ATTRIBUTES lpMutexAttributes, BOOL bInitialOwner, LPCWSTR lpName) {
    int handle;
    handle_entry_t entry = {0};
    entry.type = HANDLE_TYPE_MUTEX;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&entry.data.mutex.mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    entry.data.mutex.recursive = 1;
    entry.data.mutex.owner = 0;
    entry.data.mutex.count = 0;
    if (lpName) wcstombs(entry.name, lpName, sizeof(entry.name)-1);
    else snprintf(entry.name, sizeof(entry.name), "Mutex:%p", &entry.data.mutex.mutex);
    
    handle_create(&g_handle_table, HANDLE_TYPE_MUTEX, &entry, entry.name, &handle);
    if (bInitialOwner) {
        pthread_mutex_lock(&entry.data.mutex.mutex);
        entry.data.mutex.owner = GetCurrentThreadId();
        entry.data.mutex.count = 1;
    }
    return (HANDLE)(uintptr_t)(handle + 4);
}

BOOL WINAPI ReleaseMutex(HANDLE hMutex) {
    int handle = (int)(uintptr_t)hMutex - 4;
    handle_entry_t* e = handle_get(&g_handle_table, handle);
    if (!e || e->type != HANDLE_TYPE_MUTEX) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    
    if (e->data.mutex.owner != GetCurrentThreadId()) {
        handle_release(&g_handle_table, handle);
        SetLastError(ERROR_NOT_OWNER);
        return FALSE;
    }
    
    e->data.mutex.count--;
    if (e->data.mutex.count == 0) {
        e->data.mutex.owner = 0;
        pthread_mutex_unlock(&e->data.mutex.mutex);
    }
    
    handle_release(&g_handle_table, handle);
    return TRUE;
}

// Semaphore
HANDLE WINAPI CreateSemaphoreW(LPSECURITY_ATTRIBUTES lpSemaphoreAttributes, LONG lInitialCount,
                               LONG lMaximumCount, LPCWSTR lpName) {
    int futex_fd = syscall2(__NR_eventfd2, lInitialCount, EFD_CLOEXEC | EFD_SEMAPHORE);
    if (futex_fd < 0) { SetLastError(-futex_fd); return NULL; }
    
    int handle;
    handle_entry_t entry = {0};
    entry.type = HANDLE_TYPE_SEMAPHORE;
    entry.data.semaphore.futex = futex_fd;
    entry.data.semaphore.count = lInitialCount;
    entry.data.semaphore.max_count = lMaximumCount;
    if (lpName) wcstombs(entry.name, lpName, sizeof(entry.name)-1);
    else snprintf(entry.name, sizeof(entry.name), "Semaphore:%d", futex_fd);
    
    handle_create(&g_handle_table, HANDLE_TYPE_SEMAPHORE, &entry, entry.name, &handle);
    return (HANDLE)(uintptr_t)(handle + 4);
}

BOOL WINAPI ReleaseSemaphore(HANDLE hSemaphore, LONG lReleaseCount, LPLONG lpPreviousCount) {
    int handle = (int)(uintptr_t)hSemaphore - 4;
    handle_entry_t* e = handle_get(&g_handle_table, handle);
    if (!e || e->type != HANDLE_TYPE_SEMAPHORE) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    
    int old = __atomic_fetch_add(&e->data.semaphore.count, lReleaseCount, __ATOMIC_ACQ_REL);
    if (lpPreviousCount) *lpPreviousCount = old;
    
    // Wake waiters
    syscall4(__NR_futex, (long)&e->data.semaphore.count, FUTEX_WAKE, lReleaseCount, 0);
    
    handle_release(&g_handle_table, handle);
    return TRUE;
}

// SRW Lock (Vista+)
VOID WINAPI InitializeSRWLock(PSRWLOCK SRWLock) {
    pthread_rwlock_init(SRWLock, NULL);
}

VOID WINAPI AcquireSRWLockExclusive(PSRWLOCK SRWLock) {
    pthread_rwlock_wrlock(SRWLock);
}

VOID WINAPI AcquireSRWLockShared(PSRWLOCK SRWLock) {
    pthread_rwlock_rdlock(SRWLock);
}

VOID WINAPI ReleaseSRWLockExclusive(PSRWLOCK SRWLock) {
    pthread_rwlock_unlock(SRWLock);
}

VOID WINAPI ReleaseSRWLockShared(PSRWLOCK SRWLock) {
    pthread_rwlock_unlock(SRWLock);
}

BOOL WINAPI TryAcquireSRWLockExclusive(PSRWLOCK SRWLock) {
    return pthread_rwlock_trywrlock(SRWLock) == 0;
}

BOOL WINAPI TryAcquireSRWLockShared(PSRWLOCK SRWLock) {
    return pthread_rwlock_tryrdlock(SRWLock) == 0;
}