#pragma once
#include <stdint.h>
#include <sys/syscall.h>
#include <linux/futex.h>

// ARM64 syscall numbers (kernel 6.6+)
#define __NR_read             63
#define __NR_write            64
#define __NR_openat           56
#define __NR_close            57
#define __NR_mmap             222
#define __NR_munmap           215
#define __NR_mprotect         226
#define __NR_brk              214
#define __NR_rt_sigaction     134
#define __NR_rt_sigprocmask   135
#define __NR_rt_sigreturn     139
#define __NR_futex            98
#define __NR_nanosleep        101
#define __NR_gettid           178
#define __NR_clone            220
#define __NR_exit             93
#define __NR_exit_group       94
#define __NR_wait4            260
#define __NR_sched_yield      124
#define __NR_ioctl            29
#define __NR_pread64          67
#define __NR_pwrite64         68
#define __NR_readv            65
#define __NR_writev           66
#define __NR_pselect6         72
#define __NR_ppoll            73
#define __NR_epoll_create1    291
#define __NR_epoll_ctl        292
#define __NR_epoll_pwait      293
#define __NR_dup3             24
#define __NR_fcntl            25
#define __NR_fstat            80
#define __NR_fstatat          79
#define __NR_lseek            62
#define __NR_pipe2            59
#define __NR_eventfd2         330
#define __NR_timerfd_create   322
#define __NR_timerfd_settime  325
#define __NR_memfd_create     279
#define __NR_prlimit64        261
#define __NR_getrandom        278
#define __NR_clock_gettime    113
#define __NR_clock_nanosleep  115

// Inline syscall wrappers
static inline long syscall0(long n) {
    register long x0 asm("x0") = n;
    asm volatile("svc #0" : "+r"(x0) : : "memory");
    return x0;
}
static inline long syscall1(long n, long a1) {
    register long x0 asm("x0") = n;
    register long x1 asm("x1") = a1;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1) : "memory");
    return x0;
}
static inline long syscall2(long n, long a1, long a2) {
    register long x0 asm("x0") = n;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2) : "memory");
    return x0;
}
static inline long syscall3(long n, long a1, long a2, long a3) {
    register long x0 asm("x0") = n;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    register long x3 asm("x3") = a3;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}
static inline long syscall4(long n, long a1, long a2, long a3, long a4) {
    register long x0 asm("x0") = n;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    register long x3 asm("x3") = a3;
    register long x4 asm("x4") = a4;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
    return x0;
}
static inline long syscall5(long n, long a1, long a2, long a3, long a4, long a5) {
    register long x0 asm("x0") = n;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    register long x3 asm("x3") = a3;
    register long x4 asm("x4") = a4;
    register long x5 asm("x5") = a5;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
    return x0;
}
static inline long syscall6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
    register long x0 asm("x0") = n;
    register long x1 asm("x1") = a1;
    register long x2 asm("x2") = a2;
    register long x3 asm("x3") = a3;
    register long x4 asm("x4") = a4;
    register long x5 asm("x5") = a5;
    register long x6 asm("x6") = a6;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x6) : "memory");
    return x0;
}

// NTSTATUS codes
#define STATUS_SUCCESS                   0x00000000
#define STATUS_UNSUCCESSFUL              0xC0000001
#define STATUS_NOT_IMPLEMENTED           0xC0000002
#define STATUS_INVALID_HANDLE             0xC0000008
#define STATUS_INVALID_PARAMETER          0xC000000D
#define STATUS_NO_MEMORY                  0xC0000017
#define STATUS_ACCESS_DENIED              0xC0000022
#define STATUS_OBJECT_NAME_NOT_FOUND      0xC0000034
#define STATUS_OBJECT_PATH_NOT_FOUND      0xC0000039
#define STATUS_END_OF_FILE                0xC0000011
#define STATUS_PENDING                    0x00000010

static inline uint32_t errno_to_ntstatus(int err) {
    switch (err) {
        case 0: return STATUS_SUCCESS;
        case EPERM: case EACCES: return STATUS_ACCESS_DENIED;
        case ENOENT: return STATUS_OBJECT_NAME_NOT_FOUND;
        case ENOMEM: return STATUS_NO_MEMORY;
        case EINVAL: return STATUS_INVALID_PARAMETER;
        case EBADF: return STATUS_INVALID_HANDLE;
        default: return STATUS_UNSUCCESSFUL;
    }
}