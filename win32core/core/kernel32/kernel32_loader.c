#include <windows.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include "ntdll/ntdll_syscalls.h"
#include "loader/pe_loader.h"
#include "loader/graphics_exports.h"

static void* g_module_handles[256] = {0};
static int g_module_count = 0;

HMODULE WINAPI LoadLibraryExW(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    char path[PATH_MAX];
    wcstombs(path, lpLibFileName, sizeof(path));
    
    // Check if already loaded
    for (int i = 0; i < g_module_count; i++) {
        // Would compare paths
    }
    
    // Try our built-in DLLs first
    if (strcasecmp(path, "kernel32.dll") == 0 || strcasecmp(path, "kernelbase.dll") == 0) {
        return (HMODULE)1; // Pseudo-handle
    }
    if (strcasecmp(path, "ntdll.dll") == 0) return (HMODULE)2;
    if (strcasecmp(path, "user32.dll") == 0) return (HMODULE)3;
    if (strcasecmp(path, "gdi32.dll") == 0) return (HMODULE)4;
    if (strcasecmp(path, "advapi32.dll") == 0) return (HMODULE)5;
    if (strcasecmp(path, "shell32.dll") == 0) return (HMODULE)6;
    if (strcasecmp(path, "ole32.dll") == 0) return (HMODULE)7;
    if (strcasecmp(path, "dxgi.dll") == 0) return (HMODULE)8;
    if (strcasecmp(path, "d3d11.dll") == 0) return (HMODULE)9;
    if (strcasecmp(path, "d3d10core.dll") == 0) return (HMODULE)11;
    if (strcasecmp(path, "xinput1_4.dll") == 0) return (HMODULE)10;
    
    // Load native .so via dlopen
    void* handle = dlopen(path, RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        // Try with lib prefix
        char libpath[PATH_MAX + 10];
        snprintf(libpath, sizeof(libpath), "lib%s.so", path);
        handle = dlopen(libpath, RTLD_LAZY | RTLD_LOCAL);
    }
    
    if (!handle) {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return NULL;
    }
    
    if (g_module_count < 256) {
        g_module_handles[g_module_count++] = handle;
    }
    return (HMODULE)handle;
}

HMODULE WINAPI LoadLibraryW(LPCWSTR lpLibFileName) {
    return LoadLibraryExW(lpLibFileName, NULL, 0);
}

HMODULE WINAPI LoadLibraryA(LPCSTR lpLibFileName) {
    wchar_t wpath[PATH_MAX];
    mbstowcs(wpath, lpLibFileName, PATH_MAX);
    return LoadLibraryW(wpath);
}

FARPROC WINAPI GetProcAddress(HMODULE hModule, LPCSTR lpProcName) {
    if (hModule == (HMODULE)8)
        return (FARPROC)dxvk_resolve_graphics_export("dxgi.dll", lpProcName);
    if (hModule == (HMODULE)9)
        return (FARPROC)dxvk_resolve_graphics_export("d3d11.dll", lpProcName);
    if (hModule == (HMODULE)11)
        return (FARPROC)dxvk_resolve_graphics_export("d3d10core.dll", lpProcName);

    if (hModule == (HMODULE)1 || hModule == (HMODULE)2) { // kernel32/ntdll
        // Our exports
        if (strcmp(lpProcName, "CreateFileW") == 0) return (FARPROC)CreateFileW;
        if (strcmp(lpProcName, "ReadFile") == 0) return (FARPROC)ReadFile;
        if (strcmp(lpProcName, "WriteFile") == 0) return (FARPROC)WriteFile;
        if (strcmp(lpProcName, "CloseHandle") == 0) return (FARPROC)CloseHandle;
        if (strcmp(lpProcName, "VirtualAlloc") == 0) return (FARPROC)VirtualAlloc;
        if (strcmp(lpProcName, "VirtualFree") == 0) return (FARPROC)VirtualFree;
        if (strcmp(lpProcName, "CreateThread") == 0) return (FARPROC)CreateThread;
        if (strcmp(lpProcName, "WaitForSingleObject") == 0) return (FARPROC)WaitForSingleObject;
        if (strcmp(lpProcName, "LoadLibraryExW") == 0) return (FARPROC)LoadLibraryExW;
        if (strcmp(lpProcName, "GetProcAddress") == 0) return (FARPROC)GetProcAddress;
        // ... add all exports
    }
    
    void* handle = (void*)hModule;
    if (handle >= (void*)100) { // Real dlopen handle
        return (FARPROC)dlsym(handle, lpProcName);
    }
    
    SetLastError(ERROR_PROC_NOT_FOUND);
    return NULL;
}

BOOL WINAPI FreeLibrary(HMODULE hModule) {
    if (hModule <= (HMODULE)100) return TRUE; // Built-in
    void* handle = (void*)hModule;
    int rc = dlclose(handle);
    return rc == 0;
}

HMODULE WINAPI GetModuleHandleW(LPCWSTR lpModuleName) {
    if (!lpModuleName) return (HMODULE)1; // Current process
    char path[PATH_MAX];
    wcstombs(path, lpModuleName, sizeof(path));
    if (strcasecmp(path, "kernel32.dll") == 0) return (HMODULE)1;
    if (strcasecmp(path, "ntdll.dll") == 0) return (HMODULE)2;
    if (strcasecmp(path, "dxgi.dll") == 0) return (HMODULE)8;
    if (strcasecmp(path, "d3d11.dll") == 0) return (HMODULE)9;
    if (strcasecmp(path, "d3d10core.dll") == 0) return (HMODULE)11;
    return NULL;
}

DWORD WINAPI GetModuleFileNameW(HMODULE hModule, LPWSTR lpFilename, DWORD nSize) {
    // Return our path
    const char* self = "/data/app/com.androidvrhost-*/lib/arm64/libwin32core.so";
    mbstowcs(lpFilename, self, nSize);
    return wcslen(lpFilename);
}

// DLL entry point handling
#define DLL_PROCESS_ATTACH 1
#define DLL_THREAD_ATTACH 2
#define DLL_THREAD_DETACH 3
#define DLL_PROCESS_DETACH 0

typedef BOOL (WINAPI *DLL_ENTRY)(HINSTANCE, DWORD, LPVOID);

void call_dll_entry(HMODULE hModule, DWORD reason, LPVOID reserved) {
    if (hModule <= (HMODULE)100) return; // Built-in
    
    void* handle = (void*)hModule;
    DLL_ENTRY entry = (DLL_ENTRY)dlsym(handle, "DllMain");
    if (entry) {
        entry((HINSTANCE)hModule, reason, reserved);
    }
}

/* PE import resolver for the built-in kernel32 surface. */
void* kernel32_get_export(const char* name) {
    if (!name || (uintptr_t)name <= 0xffff) return NULL;

#define K32_EXPORT(symbol) if (strcasecmp(name, #symbol) == 0) return (void*)symbol
    K32_EXPORT(CreateFileW);
    K32_EXPORT(ReadFile);
    K32_EXPORT(WriteFile);
    K32_EXPORT(CloseHandle);
    K32_EXPORT(SetFilePointerEx);
    K32_EXPORT(VirtualAlloc);
    K32_EXPORT(VirtualFree);
    K32_EXPORT(VirtualQuery);
    K32_EXPORT(HeapCreate);
    K32_EXPORT(HeapDestroy);
    K32_EXPORT(HeapAlloc);
    K32_EXPORT(HeapFree);
    K32_EXPORT(HeapSize);
    K32_EXPORT(HeapReAlloc);
    K32_EXPORT(CreateThread);
    K32_EXPORT(GetCurrentThreadId);
    K32_EXPORT(GetCurrentThread);
    K32_EXPORT(GetThreadId);
    K32_EXPORT(SetThreadPriority);
    K32_EXPORT(SwitchToThread);
    K32_EXPORT(Sleep);
    K32_EXPORT(SleepEx);
    K32_EXPORT(WaitForSingleObject);
    K32_EXPORT(WaitForMultipleObjects);
    K32_EXPORT(LoadLibraryExW);
    K32_EXPORT(LoadLibraryW);
    K32_EXPORT(LoadLibraryA);
    K32_EXPORT(GetProcAddress);
    K32_EXPORT(FreeLibrary);
    K32_EXPORT(GetModuleHandleW);
    K32_EXPORT(GetModuleFileNameW);
    K32_EXPORT(InitializeCriticalSection);
    K32_EXPORT(InitializeCriticalSectionAndSpinCount);
    K32_EXPORT(DeleteCriticalSection);
    K32_EXPORT(EnterCriticalSection);
    K32_EXPORT(TryEnterCriticalSection);
    K32_EXPORT(LeaveCriticalSection);
    K32_EXPORT(CreateEventW);
    K32_EXPORT(SetEvent);
    K32_EXPORT(ResetEvent);
    K32_EXPORT(CreateMutexW);
    K32_EXPORT(ReleaseMutex);
    K32_EXPORT(CreateSemaphoreW);
    K32_EXPORT(ReleaseSemaphore);
    K32_EXPORT(InitializeSRWLock);
    K32_EXPORT(AcquireSRWLockExclusive);
    K32_EXPORT(AcquireSRWLockShared);
    K32_EXPORT(ReleaseSRWLockExclusive);
    K32_EXPORT(ReleaseSRWLockShared);
    K32_EXPORT(TryAcquireSRWLockExclusive);
    K32_EXPORT(TryAcquireSRWLockShared);
#undef K32_EXPORT

    return NULL;
}
