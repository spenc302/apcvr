#!/usr/bin/env python3
from pathlib import Path
import sys

root = Path(sys.argv[1])

def replace_once(path, old, new):
    file = root / path
    text = file.read_text()
    if old not in text:
        raise SystemExit(f"Expected source anchor missing in {path}: {old[:100]!r}")
    file.write_text(text.replace(old, new, 1))

replace_once(
    "include/wine/vulkan.h",
    '#define VK_KHR_WIN32_SURFACE_EXTENSION_NAME "VK_KHR_win32_surface"\n',
    '#define VK_KHR_WIN32_SURFACE_EXTENSION_NAME "VK_KHR_win32_surface"\n'
    '#define VK_KHR_ANDROID_SURFACE_EXTENSION_NAME "VK_KHR_android_surface"\n'
)
replace_once(
    "include/wine/vulkan.h",
    '#define ALL_VK_INSTANCE_EXTS ALL_VK_CLIENT_INSTANCE_EXTS \\\n',
    '#define ALL_VK_INSTANCE_EXTS ALL_VK_CLIENT_INSTANCE_EXTS \\\n'
    '    USE_VK_EXT(VK_KHR_android_surface) \\\n'
)
replace_once(
    "dlls/ntdll/unix/loader.c",
    '    char error[1024];\n',
    '    char error[1024];\n    error[0] = 0;\n'
)
replace_once(
    "dlls/wineandroid.drv/Makefile.in",
    '\topengl.c \\\n\twindow.c \\\n',
    '\topengl.c \\\n\tvulkan.c \\\n\twindow.c \\\n'
)
replace_once(
    "dlls/wineandroid.drv/android.h",
    'extern UINT ANDROID_OpenGLInit( UINT version, const struct opengl_funcs *opengl_funcs, const struct opengl_driver_funcs **driver_funcs );\n',
    'extern UINT ANDROID_OpenGLInit( UINT version, const struct opengl_funcs *opengl_funcs, const struct opengl_driver_funcs **driver_funcs );\n'
    'extern UINT ANDROID_VulkanInit( UINT version, void *vulkan_handle, const struct vulkan_driver_funcs **driver_funcs );\n'
)
replace_once(
    "dlls/wineandroid.drv/init.c",
    '    .pOpenGLInit = ANDROID_OpenGLInit,\n',
    '    .pOpenGLInit = ANDROID_OpenGLInit,\n'
    '    .pVulkanInit = ANDROID_VulkanInit,\n'
)

vulkan_source = r'''/*
 * Android Vulkan WSI bridge for Wine's Android user driver.
 *
 * The Android surface is backed by the ANativeWindow supplied by WineActivity.
 * This implementation deliberately keeps the native-window reference alive
 * for the lifetime of the Vulkan client surface.
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <android/native_window.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "android.h"
#include "wine/debug.h"
#include "wine/vulkan.h"
#include "wine/vulkan_driver.h"
#include <vulkan/vulkan_android.h>

#ifndef VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR
#define VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR ((VkStructureType)1000008000)
#endif

WINE_DEFAULT_DEBUG_CHANNEL(vulkan);

struct android_vulkan_client_surface
{
    struct client_surface client;
    ANativeWindow *window;
    BOOL uses_encoder_window;
};

static void android_vulkan_client_surface_destroy(struct client_surface *client)
{
    struct android_vulkan_client_surface *surface =
        CONTAINING_RECORD(client, struct android_vulkan_client_surface, client);
    if (surface->window)
    {
        if (surface->uses_encoder_window) pANativeWindow_release(surface->window);
        else release_ioctl_window(surface->window);
    }
}

static void android_vulkan_client_surface_detach(struct client_surface *client) {}
static void android_vulkan_client_surface_update(struct client_surface *client) {}
static void android_vulkan_client_surface_present(struct client_surface *client, HDC hdc) {}

static const struct client_surface_funcs android_vulkan_client_surface_funcs =
{
    .destroy = android_vulkan_client_surface_destroy,
    .detach = android_vulkan_client_surface_detach,
    .update = android_vulkan_client_surface_update,
    .present = android_vulkan_client_surface_present,
};

static void *android_vulkan_loader;
static PFN_vkGetInstanceProcAddr android_get_instance_proc_addr;

static PFN_vkCreateAndroidSurfaceKHR get_create_android_surface(
    const struct vulkan_instance *instance)
{
    if (!android_vulkan_loader)
    {
        android_vulkan_loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!android_vulkan_loader)
        {
            ERR("Failed to load Android Vulkan loader: %s\n", dlerror());
            return NULL;
        }
        android_get_instance_proc_addr =
            (PFN_vkGetInstanceProcAddr)dlsym(android_vulkan_loader, "vkGetInstanceProcAddr");
    }
    if (!android_get_instance_proc_addr)
    {
        ERR("vkGetInstanceProcAddr is unavailable in libvulkan.so\n");
        return NULL;
    }
    return (PFN_vkCreateAndroidSurfaceKHR)android_get_instance_proc_addr(
        instance->host.instance, "vkCreateAndroidSurfaceKHR");
}

static VkResult android_vulkan_surface_create(
    HWND hwnd, const struct vulkan_instance *instance, VkSurfaceKHR *handle,
    struct client_surface **client)
{
    struct android_vulkan_client_surface *surface;
    VkAndroidSurfaceCreateInfoKHR info = {0};
    PFN_vkCreateAndroidSurfaceKHR create_surface;
    VkResult result;

    TRACE("%p %p %p %p\n", hwnd, instance, handle, client);

    if (!(surface = (struct android_vulkan_client_surface *)client_surface_create(
              sizeof(*surface), &android_vulkan_client_surface_funcs, hwnd)))
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    surface->uses_encoder_window = FALSE;
    {
        typedef ANativeWindow *(*get_encoder_window_fn)(void);
        static void *host_library;
        if (!host_library)
            host_library = dlopen("libapcvr_runtime.so", RTLD_NOW | RTLD_NOLOAD);
        get_encoder_window_fn get_encoder_window = host_library ?
            (get_encoder_window_fn)dlsym(host_library, "apcvr_acquire_encoder_window") : NULL;
        if (!get_encoder_window)
            get_encoder_window = (get_encoder_window_fn)dlsym(RTLD_DEFAULT, "apcvr_acquire_encoder_window");
        if (get_encoder_window)
        {
            surface->window = get_encoder_window();
            surface->uses_encoder_window = surface->window != NULL;
        }
    }
    if (!surface->window) surface->window = get_client_window(hwnd);
    if (!surface->window)
    {
        client_surface_release(&surface->client);
        return VK_ERROR_SURFACE_LOST_KHR;
    }

    create_surface = get_create_android_surface(instance);
    if (!create_surface)
    {
        client_surface_release(&surface->client);
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }

    info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    info.window = (struct ANativeWindow *)surface->window;
    result = create_surface(instance->host.instance, &info, NULL, handle);
    if (result != VK_SUCCESS)
    {
        ERR("vkCreateAndroidSurfaceKHR failed: %d\n", result);
        client_surface_release(&surface->client);
        return result;
    }

    *client = &surface->client;
    return VK_SUCCESS;
}

static VkBool32 android_get_physical_device_presentation_support(
    struct vulkan_physical_device *physical_device, uint32_t queue)
{
    /* Android has no VK_KHR_android_surface queue-family query. The actual
     * VkSurfaceKHR support is checked by vkGetPhysicalDeviceSurfaceSupportKHR. */
    return VK_TRUE;
}

static void android_map_instance_extensions(struct vulkan_instance_extensions *extensions)
{
    if (extensions->has_VK_KHR_win32_surface)
        extensions->has_VK_KHR_android_surface = 1;
    if (extensions->has_VK_KHR_android_surface)
        extensions->has_VK_KHR_win32_surface = 1;
}

static void android_map_device_extensions(struct vulkan_device_extensions *extensions)
{
    if (extensions->has_VK_KHR_external_memory_win32)
        extensions->has_VK_KHR_external_memory_fd = 1;
    if (extensions->has_VK_KHR_external_memory_fd)
        extensions->has_VK_KHR_external_memory_win32 = 1;
    if (extensions->has_VK_KHR_external_semaphore_win32)
        extensions->has_VK_KHR_external_semaphore_fd = 1;
    if (extensions->has_VK_KHR_external_semaphore_fd)
        extensions->has_VK_KHR_external_semaphore_win32 = 1;
    if (extensions->has_VK_KHR_external_fence_win32)
        extensions->has_VK_KHR_external_fence_fd = 1;
    if (extensions->has_VK_KHR_external_fence_fd)
        extensions->has_VK_KHR_external_fence_win32 = 1;
}

static const struct vulkan_driver_funcs android_vulkan_driver_funcs =
{
    .p_vulkan_surface_create = android_vulkan_surface_create,
    .p_get_physical_device_presentation_support = android_get_physical_device_presentation_support,
    .p_map_instance_extensions = android_map_instance_extensions,
    .p_map_device_extensions = android_map_device_extensions,
};

UINT ANDROID_VulkanInit(UINT version, void *vulkan_handle,
                        const struct vulkan_driver_funcs **driver_funcs)
{
    if (version != WINE_VULKAN_DRIVER_VERSION)
    {
        ERR("version mismatch, win32u wants %u but driver has %u\n",
            version, WINE_VULKAN_DRIVER_VERSION);
        return STATUS_INVALID_PARAMETER;
    }
    android_vulkan_loader = vulkan_handle;
    if (android_vulkan_loader)
        android_get_instance_proc_addr =
            (PFN_vkGetInstanceProcAddr)dlsym(android_vulkan_loader, "vkGetInstanceProcAddr");
    if (!android_get_instance_proc_addr) android_vulkan_loader = NULL;
    *driver_funcs = &android_vulkan_driver_funcs;
    return STATUS_SUCCESS;
}
'''
(root / "dlls/wineandroid.drv/vulkan.c").write_text(vulkan_source)

build_script = root / "build-scripts/build-step-arm64ec.sh"
text = build_script.read_text()
if "--enable-wineandroid_drv=no" not in text:
    raise SystemExit("Expected disabled Android driver configure option not found.")
build_script.write_text(text.replace("--enable-wineandroid_drv=no", "", 1))
print("Patched Wine Android driver with Vulkan Android-surface support.")
