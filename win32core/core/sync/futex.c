#include <linux/futex.h>
#include <sys/time.h>
#include "../../ntdll/ntdll_syscalls.h"

// Wait on futex
int futex_wait(int* uaddr, int val, const struct timespec* timeout) {
    return syscall6(__NR_futex, (long)uaddr, FUTEX_WAIT_BITSET, val, (long)timeout, 0, 0xFFFFFFFF);
}

// Wake futex waiters
int futex_wake(int* uaddr, int count) {
    return syscall4(__NR_futex, (long)uaddr, FUTEX_WAKE, count, 0);
}

// Requeue (for condition variables)
int futex_requeue(int* uaddr1, int* uaddr2, int wake, int requeue) {
    return syscall6(__NR_futex, (long)uaddr1, FUTEX_CMP_REQUEUE, wake, (long)requeue, (long)uaddr2, 0);
}

// Priority inheritance mutex support
int futex_lock_pi(int* uaddr, const struct timespec* timeout) {
    return syscall6(__NR_futex, (long)uaddr, FUTEX_LOCK_PI, 0, (long)timeout, 0, 0);
}

int futex_unlock_pi(int* uaddr) {
    return syscall4(__NR_futex, (long)uaddr, FUTEX_UNLOCK_PI, 0, 0);
}