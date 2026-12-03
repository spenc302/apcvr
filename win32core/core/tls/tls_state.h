#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint64_t win32_tls_key;
int win32_tls_initialize(void);
void win32_tls_shutdown(void);
#ifdef __cplusplus
}
#endif
