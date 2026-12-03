#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve exports implemented by the DXVK shared libraries packaged with the app.
 * Returns NULL for unsupported DLLs, names, or ordinal-only imports.
 */
void* dxvk_resolve_graphics_export(const char* dll_name, const char* symbol_name);

#ifdef __cplusplus
}
#endif
