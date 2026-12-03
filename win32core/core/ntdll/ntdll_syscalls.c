#include "ntdll_syscalls.h"
win32_status win32_nt_query_version(uint32_t *major, uint32_t *minor, uint32_t *build) {
    if (major) *major = 0;
    if (minor) *minor = 0;
    if (build) *build = 0;
    return WIN32_STATUS_NOT_IMPLEMENTED;
}
