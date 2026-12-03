#include <windows.h>
#include "../../ntdll/ntdll_syscalls.h"
#include "../../handle/handle_table.h"

extern handle_table_t g_handle_table;

// VirtualAlloc - Reserve/commit memory
LPVOID WINAPI VirtualAlloc(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect) {
    int prot = 0;
    if (flProtect & PAGE_READONLY) prot |= PROT_READ;
    if (flProtect & PAGE_READWRITE) prot |= PROT_READ | PROT_WRITE;
    if (flProtect & PAGE_WRITECOPY) prot |= PROT_READ | PROT_WRITE;
    if (flProtect & PAGE_EXECUTE) prot |= PROT_EXEC;
    if (flProtect & PAGE_EXECUTE_READ) prot |= PROT_EXEC | PROT_READ;
    if (flProtect & PAGE_EXECUTE_READWRITE) prot |= PROT_EXEC | PROT_READ | PROT_WRITE;
    if (flProtect & PAGE_EXECUTE_WRITECOPY) prot |= PROT_EXEC | PROT_READ | PROT_WRITE;
    if (flProtect & PAGE_NOACCESS) prot = PROT_NONE;
    if (flProtect & PAGE_GUARD) prot |= PROT_READ | PROT_WRITE; // Guard pages not directly supported
    
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    if (flAllocationType & MEM_RESERVE) flags |= MAP_NORESERVE;
    if (flAllocationType & MEM_COMMIT) flags &= ~MAP_NORESERVE;
    if (flAllocationType & MEM_LARGE_PAGES) return NULL; // Not supported
    if (flAllocationType & MEM_PHYSICAL) return NULL;
    if (flAllocationType & MEM_RESET) return lpAddress; // No-op
    if (flAllocationType & MEM_RESET_UNDO) return lpAddress;
    if (flAllocationType & MEM_TOP_DOWN) return NULL;
    if (lpAddress && (flAllocationType & MEM_RESERVE)) flags |= MAP_FIXED;
    
    long addr = syscall6(__NR_mmap, (long)lpAddress, dwSize, prot, flags, -1, 0);
    if (addr < 0) { SetLastError(-addr); return NULL; }
    
    // Track in handle table for VirtualFree
    handle_entry_t entry = {0};
    entry.type = HANDLE_TYPE_MEMORY;
    entry.data.memory.fd = -1;
    entry.data.memory.ptr = (void*)addr;
    entry.data.memory.offset = 0;
    entry.data.memory.size = dwSize;
    snprintf(entry.name, sizeof(entry.name), "VirtualAlloc:%p", (void*)addr);
    
    int handle;
    handle_create(&g_handle_table, HANDLE_TYPE_MEMORY, &entry, entry.name, &handle);
    
    return (LPVOID)addr;
}

BOOL WINAPI VirtualFree(LPVOID lpAddress, SIZE_T dwSize, DWORD dwFreeType) {
    if (dwFreeType & MEM_DECOMMIT) {
        // Decommit: mprotect PROT_NONE
        int prot = PROT_NONE;
        long ret = syscall3(__NR_mprotect, (long)lpAddress, dwSize, prot);
        if (ret < 0) { SetLastError(-ret); return FALSE; }
        return TRUE;
    }
    if (dwFreeType & MEM_RELEASE) {
        // Release: munmap
        long ret = syscall2(__NR_munmap, (long)lpAddress, dwSize);
        if (ret < 0) { SetLastError(-ret); return FALSE; }
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

SIZE_T WINAPI VirtualQuery(LPCVOID lpAddress, PMEMORY_BASIC_INFORMATION lpBuffer, SIZE_T dwLength) {
    // Minimal implementation - return basic info
    if (dwLength < sizeof(MEMORY_BASIC_INFORMATION)) return 0;
    
    lpBuffer->BaseAddress = lpAddress;
    lpBuffer->AllocationBase = lpAddress;
    lpBuffer->AllocationProtect = PAGE_READWRITE;
    lpBuffer->RegionSize = 0x10000; // 64KB guess
    lpBuffer->State = MEM_COMMIT;
    lpBuffer->Protect = PAGE_READWRITE;
    lpBuffer->Type = MEM_PRIVATE;
    return sizeof(MEMORY_BASIC_INFORMATION);
}

HANDLE WINAPI HeapCreate(DWORD flOptions, SIZE_T dwInitialSize, SIZE_T dwMaximumSize) {
    // Use process heap via malloc
    return (HANDLE)1; // Pseudo-handle for process heap
}

BOOL WINAPI HeapDestroy(HANDLE hHeap) {
    return hHeap == (HANDLE)1;
}

LPVOID WINAPI HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes) {
    return malloc(dwBytes);
}

BOOL WINAPI HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem) {
    free(lpMem);
    return TRUE;
}

SIZE_T WINAPI HeapSize(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem) {
    return 0; // Not implemented
}

LPVOID WINAPI HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes) {
    return realloc(lpMem, dwBytes);
}