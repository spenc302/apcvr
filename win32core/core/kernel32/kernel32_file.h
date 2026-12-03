#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int32_t win32_create_file_utf8(const char *path, int flags, int mode);
#ifdef __cplusplus
}
#endif
