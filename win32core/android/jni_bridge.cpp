#include <jni.h>
#include <android/log.h>

// Forward declarations for ntdll/kernel32 exports
extern "C" void ntdll_init();
extern "C" void* ntdll_get_export(const char* name);
extern "C" void* kernel32_get_export(const char* name);