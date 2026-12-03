#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t win32_status;
#define WIN32_STATUS_NOT_IMPLEMENTED ((win32_status)0xC0000002)
win32_status win32_nt_query_version(uint32_t *major, uint32_t *minor, uint32_t *build);

#ifdef __cplusplus
}
#endif
