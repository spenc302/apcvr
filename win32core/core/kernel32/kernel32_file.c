#include "kernel32_file.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
int32_t win32_create_file_utf8(const char *path, int flags, int mode) {
    if (!path) return -1;
    return (int32_t)open(path, flags, (mode_t)mode);
}
