#include <windows.h>  // Win32 types
#include "../../ntdll/ntdll_syscalls.h"
#include "../../handle/handle_table.h"

extern handle_table_t g_handle_table;

static int win32_path_to_android(const wchar_t* win32_path, char* out, size_t out_size) {
    // Convert \\?\C:\path → /mnt/c/path, Z:\ → /, etc.
    // Simplified: assume Z:\ maps to /
    if (wcsncmp(win32_path, L"Z:", 2) == 0) {
        snprintf(out, out_size, "/%ls", win32_path + 2);
        return 1;
    }
    if (wcsncmp(win32_path, L"\\??\\", 4) == 0) win32_path += 4;
    if (wcsncmp(win32_path, L"C:", 2) == 0) {
        snprintf(out, out_size, "/mnt/c/%ls", win32_path + 2);
        return 1;
    }
    // Fallback: treat as relative to CWD
    wcstombs(out, win32_path, out_size);
    return 1;
}

HANDLE WINAPI CreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                          LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                          DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    char android_path[PATH_MAX];
    if (!win32_path_to_android(lpFileName, android_path, sizeof(android_path))) {
        SetLastError(ERROR_BAD_PATHNAME);
        return INVALID_HANDLE_VALUE;
    }
    
    int oflags = 0;
    if (dwDesiredAccess & GENERIC_READ) oflags |= O_RDONLY;
    if (dwDesiredAccess & GENERIC_WRITE) oflags |= O_WRONLY;
    if ((dwDesiredAccess & (GENERIC_READ|GENERIC_WRITE)) == (GENERIC_READ|GENERIC_WRITE))
        oflags = O_RDWR;
    
    switch (dwCreationDisposition) {
        case CREATE_NEW: oflags |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS: oflags |= O_CREAT | O_TRUNC; break;
        case OPEN_EXISTING: break;
        case OPEN_ALWAYS: oflags |= O_CREAT; break;
        case TRUNCATE_EXISTING: oflags |= O_TRUNC; break;
        default: SetLastError(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE;
    }
    
    if (dwFlagsAndAttributes & FILE_FLAG_OVERLAPPED) oflags |= O_NONBLOCK;
    
    long fd = syscall3(__NR_openat, AT_FDCWD, (long)android_path, oflags | O_CLOEXEC);
    if (fd < 0) { SetLastError(-fd); return INVALID_HANDLE_VALUE; }
    
    int handle;
    handle_entry_t entry = {0};
    entry.type = HANDLE_TYPE_FILE;
    entry.data.fd = (int)fd;
    strncpy(entry.name, android_path, sizeof(entry.name)-1);
    
    if (handle_create(&g_handle_table, HANDLE_TYPE_FILE, &entry, android_path, &handle) != 0) {
        syscall1(__NR_close, fd);
        SetLastError(ERROR_TOO_MANY_OPEN_FILES);
        return INVALID_HANDLE_VALUE;
    }
    return (HANDLE)(uintptr_t)(handle + 4);
}

BOOL WINAPI ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead,
                     LPDWORD lpNumberOfBytesRead, LPOVERLAPPED lpOverlapped) {
    handle_entry_t* e = handle_get(&g_handle_table, (int)(uintptr_t)hFile - 4);
    if (!e || e->type != HANDLE_TYPE_FILE) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    
    long bytes = syscall3(__NR_read, e->data.fd, (long)lpBuffer, nNumberOfBytesToRead);
    if (bytes < 0) { SetLastError(-bytes); handle_release(&g_handle_table, (int)(uintptr_t)hFile - 4); return FALSE; }
    
    if (lpNumberOfBytesRead) *lpNumberOfBytesRead = (DWORD)bytes;
    handle_release(&g_handle_table, (int)(uintptr_t)hFile - 4);
    return TRUE;
}

BOOL WINAPI WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite,
                      LPDWORD lpNumberOfBytesWritten, LPOVERLAPPED lpOverlapped) {
    handle_entry_t* e = handle_get(&g_handle_table, (int)(uintptr_t)hFile - 4);
    if (!e || e->type != HANDLE_TYPE_FILE) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    
    long bytes = syscall3(__NR_write, e->data.fd, (long)lpBuffer, nNumberOfBytesToWrite);
    if (bytes < 0) { SetLastError(-bytes); handle_release(&g_handle_table, (int)(uintptr_t)hFile - 4); return FALSE; }
    
    if (lpNumberOfBytesWritten) *lpNumberOfBytesWritten = (DWORD)bytes;
    handle_release(&g_handle_table, (int)(uintptr_t)hFile - 4);
    return TRUE;
}

BOOL WINAPI CloseHandle(HANDLE hObject) {
    if (hObject == INVALID_HANDLE_VALUE || hObject == NULL) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    int handle = (int)(uintptr_t)hObject - 4;
    handle_entry_t* e = handle_get(&g_handle_table, handle);
    if (!e) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (e->type == HANDLE_TYPE_FILE) syscall1(__NR_close, e->data.fd);
    handle_release(&g_handle_table, handle);
    handle_release(&g_handle_table, handle); // Destroy
    return TRUE;
}

BOOL WINAPI SetFilePointerEx(HANDLE hFile, LARGE_INTEGER liDistanceToMove,
                             PLARGE_INTEGER lpNewFilePointer, DWORD dwMoveMethod) {
    handle_entry_t* e = handle_get(&g_handle_table, (int)(uintptr_t)hFile - 4);
    if (!e || e->type != HANDLE_TYPE_FILE) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    int whence = (dwMoveMethod == FILE_BEGIN) ? SEEK_SET : (dwMoveMethod == FILE_CURRENT) ? SEEK_CUR : SEEK_END;
    off_t pos = syscall3(__NR_lseek, e->data.fd, liDistanceToMove.QuadPart, whence);
    if (pos < 0) { SetLastError(-pos); handle_release(&g_handle_table, (int)(uintptr_t)hFile - 4); return FALSE; }
    if (lpNewFilePointer) lpNewFilePointer->QuadPart = pos;
    handle_release(&g_handle_table, (int)(uintptr_t)hFile - 4);
    return TRUE;
}