#include "ntdll_syscalls.h"
#include <stddef.h>

// Stub implementations - replace with real logic
uint32_t NtAllocateVirtualMemory(intptr_t process, void** base, uintptr_t zero_bits, 
                                  size_t* size, uint32_t allocation_type, uint32_t protect) {
    int prot = 0;
    if (protect & 0x01) prot |= PROT_READ;      // PAGE_READONLY
    if (protect & 0x02) prot |= PROT_WRITE;     // PAGE_READWRITE
    if (protect & 0x04) prot |= PROT_READ;      // PAGE_WRITECOPY
    if (protect & 0x10) prot |= PROT_EXEC;      // PAGE_EXECUTE
    if (protect & 0x20) prot |= PROT_EXEC | PROT_READ; // PAGE_EXECUTE_READ
    if (protect & 0x40) prot |= PROT_EXEC | PROT_READ | PROT_WRITE; // PAGE_EXECUTE_READWRITE
    
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    if (allocation_type & 0x1000) flags |= MAP_FIXED; // MEM_RESERVE
    if (allocation_type & 0x2000) flags &= ~MAP_ANONYMOUS; // MEM_COMMIT
    
    long addr = syscall6(__NR_mmap, (long)*base, *size, prot, flags, -1, 0);
    if (addr < 0) return errno_to_ntstatus(-addr);
    *base = (void*)addr;
    return STATUS_SUCCESS;
}

uint32_t NtFreeVirtualMemory(intptr_t process, void** base, size_t* size, uint32_t free_type) {
    long ret = syscall2(__NR_munmap, (long)*base, *size);
    return ret < 0 ? errno_to_ntstatus(-ret) : STATUS_SUCCESS;
}

uint32_t NtCreateFile(intptr_t* handle, uint32_t access, void* object_attr, void* io_status,
                       int64_t* alloc_size, uint32_t file_attr, uint32_t share_access,
                       uint32_t create_disp, uint32_t create_options, void* ea_buffer, uint32_t ea_length) {
    // Minimal stub - real impl in kernel32_file.c
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t NtReadFile(intptr_t handle, void* event, void* apc, void* apc_ctx, void* io_status,
                     void* buffer, uint32_t length, int64_t* offset, void* key) {
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t NtWriteFile(intptr_t handle, void* event, void* apc, void* apc_ctx, void* io_status,
                      const void* buffer, uint32_t length, int64_t* offset, void* key) {
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t NtClose(intptr_t handle) {
    return STATUS_SUCCESS; // Handled by handle table
}

uint32_t NtCreateThread(intptr_t* handle, uint32_t access, void* object_attr, intptr_t process,
                         void* client_id, void* thread_ctx, void* user_stack, int boolean) {
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t NtWaitForSingleObject(intptr_t handle, int alertable, int64_t* timeout) {
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t NtQueryInformationProcess(intptr_t handle, uint32_t info_class, void* info, 
                                    uint32_t info_len, uint32_t* return_len) {
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t LdrLoadDll(void* search_path, uint32_t* flags, void* module_name, void* handle) {
    return STATUS_NOT_IMPLEMENTED;
}

uint32_t RtlAddVectoredExceptionHandler(uint32_t first, void* handler, void** handle) {
    return STATUS_SUCCESS;
}

void KiUserExceptionDispatcher(void* context, void* record) {
    // Exception entry point - set up by TLS
}

void* ntdll_get_export(const char* name) {
    if (!name || (uintptr_t)name <= 0xffff) return NULL;

#define NTDLL_EXPORT(symbol) if (strcmp(name, #symbol) == 0) return (void*)symbol
    NTDLL_EXPORT(NtAllocateVirtualMemory);
    NTDLL_EXPORT(NtFreeVirtualMemory);
    NTDLL_EXPORT(NtCreateFile);
    NTDLL_EXPORT(NtReadFile);
    NTDLL_EXPORT(NtWriteFile);
    NTDLL_EXPORT(NtClose);
    NTDLL_EXPORT(NtCreateThread);
    NTDLL_EXPORT(NtWaitForSingleObject);
    NTDLL_EXPORT(NtQueryInformationProcess);
    NTDLL_EXPORT(LdrLoadDll);
    NTDLL_EXPORT(RtlAddVectoredExceptionHandler);
    NTDLL_EXPORT(KiUserExceptionDispatcher);
#undef NTDLL_EXPORT

    return NULL;
}
