#include "graphics_exports.h"

#include <dlfcn.h>
#include <stdint.h>
#include <mutex>
#include <strings.h>

namespace {

struct DxvkModule {
    const char* dll;
    const char* soname;
    void* handle;
};

DxvkModule g_modules[] = {
    { "dxgi.dll",       "libdxvk_dxgi.so",       nullptr },
    { "d3d11.dll",      "libdxvk_d3d11.so",      nullptr },
    { "d3d10core.dll",  "libdxvk_d3d10core.so",  nullptr },
};

std::mutex g_moduleMutex;

void* resolveFromModule(const char* dllName, const char* symbolName) {
    if (!dllName || !symbolName)
        return nullptr;

    /* PE ordinal imports are encoded by the loader as low pointer values.
     * The Android DXVK build does not publish a verified ordinal map, so
     * do not guess ordinal-to-name relationships.
     */
    if (reinterpret_cast<uintptr_t>(symbolName) <= 0xffff)
        return nullptr;

    for (auto& module : g_modules) {
        if (strcasecmp(dllName, module.dll) != 0)
            continue;

        std::lock_guard<std::mutex> lock(g_moduleMutex);

        if (!module.handle) {
            module.handle = dlopen(module.soname, RTLD_NOW | RTLD_LOCAL);
            if (!module.handle)
                return nullptr;
        }

        return dlsym(module.handle, symbolName);
    }

    /* DXVK does not provide d3d10.dll or d3d10_1.dll export shims.
     * Its D3D10 implementation is exposed through d3d10core.dll and
     * the D3D11 runtime. Do not misroute D3D10CreateDevice to a
     * function with a different ABI.
     */
    return nullptr;
}

}

extern "C" void* dxvk_resolve_graphics_export(
        const char* dll_name,
        const char* symbol_name) {
    return resolveFromModule(dll_name, symbol_name);
}
