#pragma once
#include <stdint.h>
typedef uint64_t win32_handle;
int win32_handle_table_init(void);
void win32_handle_table_shutdown(void);
