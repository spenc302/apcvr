#!/usr/bin/env python3
"""Install APCVR's versioned ARM64EC PE-to-Unix bridge in the pinned Wine tree."""
from pathlib import Path
import shutil
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: patch_wine_gpu_bridge.py WINE_SOURCE_ROOT")

root = Path(sys.argv[1]).resolve()
repo_root = Path(__file__).resolve().parents[2]
module = root / "dlls/winevulkan"

def replace_once(path, old, new):
    file = root / path
    source = file.read_text()
    if new in source:
        return
    if old not in source:
        raise SystemExit(f"Expected Wine bridge anchor missing in {path}: {old[:120]!r}")
    file.write_text(source.replace(old, new, 1))

module.mkdir(parents=True, exist_ok=True)
shutil.copyfile(
    repo_root / "runtime/include/apcvr_gpu_bridge.h",
    module / "apcvr_gpu_bridge.h",
)

# Export a PE entry point to ARM64EC callers; it crosses into the ELF side only
# through Wine's native unixlib dispatcher.
replace_once(
    "dlls/winevulkan/winevulkan.spec",
    "@ stdcall -private vk_icdNegotiateLoaderICDInterfaceVersion(ptr)\n",
    "@ stdcall -private vk_icdNegotiateLoaderICDInterfaceVersion(ptr)\n"
    "@ stdcall apcvrGpuBrokerCall(ptr)\n",
)
replace_once(
    "dlls/winevulkan/loader.c",
    '#include "vulkan_loader.h"\n',
    '#include "vulkan_loader.h"\n#include "apcvr_gpu_bridge.h"\n',
)
replace_once(
    "dlls/winevulkan/loader.c",
    """static BOOL  wine_vk_init_once(void)
{
    static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;

    return InitOnceExecuteOnce(&init_once, wine_vk_init, NULL, NULL);
}
""",
    """static BOOL  wine_vk_init_once(void)
{
    static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;

    return InitOnceExecuteOnce(&init_once, wine_vk_init, NULL, NULL);
}

/* Versioned PE entry point used by the ARM64EC OpenXR provider. */
NTSTATUS WINAPI apcvrGpuBrokerCall(ApcvrGpuBridgeRequest *request)
{
    if (!request || request->size != sizeof(*request) ||
        request->version != APCVR_GPU_BRIDGE_VERSION)
        return STATUS_INVALID_PARAMETER;
    if (!wine_vk_init_once())
        return STATUS_UNSUCCESSFUL;
    return UNIX_CALL(apcvr_gpu_broker_call, request);
}
""",
)
replace_once(
    "dlls/winevulkan/loader_thunks.h",
    "    unix_vkWriteMicromapsPropertiesEXT,\n    unix_count,",
    "    unix_vkWriteMicromapsPropertiesEXT,\n    unix_apcvr_gpu_broker_call,\n    unix_count,",
)
replace_once(
    "dlls/winevulkan/loader_thunks.h",
    "#endif /* __WINE_VULKAN_LOADER_THUNKS_H */",
    """struct apcvr_gpu_broker_call_params
{
    uint32_t size;
    uint32_t version;
    uint32_t operation;
    uint32_t flags;
    int32_t result;
    uint32_t capabilities;
    uint64_t frame_id;
    uint64_t buffer_id;
    uint64_t physical_device;
    uint64_t device;
    uint64_t queue;
    uint64_t left_image;
    uint64_t right_image;
    uint64_t producer_semaphore;
    uint64_t output_image;
    uint32_t queue_family;
    uint32_t left_layout;
    uint32_t right_layout;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t reserved[4];
};

#endif /* __WINE_VULKAN_LOADER_THUNKS_H */""",
)
replace_once(
    "dlls/winevulkan/vulkan_private.h",
    "NTSTATUS vk_is_available_device_function32(void *arg);\n",
    "NTSTATUS vk_is_available_device_function32(void *arg);\n"
    "NTSTATUS apcvr_gpu_broker_call(void *arg);\n",
)
replace_once(
    "dlls/winevulkan/vulkan.c",
    "#include <time.h>\n",
    "#include <time.h>\n#include <errno.h>\n#include <stddef.h>\n",
)
replace_once(
    "dlls/winevulkan/vulkan.c",
    '#include "vulkan_private.h"\n#include "apcvr_wine_gpu_broker.h"\n',
    '#include "vulkan_private.h"\n#include "apcvr_gpu_bridge.h"\n#include "apcvr_wine_gpu_broker.h"\n',
)
replace_once(
    "dlls/winevulkan/vulkan.c",
    "void wine_vkDestroyDevice(VkDevice client_device, const VkAllocationCallbacks *allocator)\n",
    """NTSTATUS apcvr_gpu_broker_call(void *arg)
{
    struct apcvr_gpu_broker_call_params *params = arg;
    VkImage output_image = VK_NULL_HANDLE;
    struct vulkan_physical_device *physical_device;
    struct vulkan_device *device;
    struct vulkan_semaphore *semaphore;

    if (!params || params->size != sizeof(*params) ||
        params->version != APCVR_GPU_BRIDGE_VERSION ||
        params->reserved[0] || params->reserved[1] ||
        params->reserved[2] || params->reserved[3])
        return STATUS_INVALID_PARAMETER;

    C_ASSERT(sizeof(*params) == sizeof(ApcvrGpuBridgeRequest));
    C_ASSERT(offsetof(struct apcvr_gpu_broker_call_params, physical_device) ==
             offsetof(ApcvrGpuBridgeRequest, physical_device));
    C_ASSERT(offsetof(struct apcvr_gpu_broker_call_params, output_image) ==
             offsetof(ApcvrGpuBridgeRequest, output_image));
    C_ASSERT(offsetof(struct apcvr_gpu_broker_call_params, reserved) ==
             offsetof(ApcvrGpuBridgeRequest, reserved));

    params->result = -EINVAL;
    params->capabilities = 0;
    params->output_image = 0;
    if (!apcvr_wine_gpu_broker_ready())
        params->result = -ENOTCONN;
    else if (params->operation == APCVR_GPU_BRIDGE_QUERY)
    {
        /* This is transport availability only. Device importability is
         * established by ALLOCATE_RGBA8 on the actual DXVK Vulkan device. */
        params->capabilities = APCVR_GPU_BRIDGE_CAP_BROKER;
        if (params->device)
        {
            device = vulkan_device_from_handle((VkDevice)(UINT_PTR)params->device);
            if (device && apcvr_wine_gpu_broker_device_supports_external(
                    device->host.device))
                params->capabilities |= APCVR_GPU_BRIDGE_CAP_AHARDWAREBUFFER_VULKAN |
                    APCVR_GPU_BRIDGE_CAP_SYNC_FD |
                    APCVR_GPU_BRIDGE_CAP_FOREIGN_QUEUE;
        }
        params->result = 0;
    }
    else if (params->operation == APCVR_GPU_BRIDGE_ALLOCATE_RGBA8)
    {
        if (!params->physical_device || !params->device ||
            !params->width || !params->height ||
            params->width > 4096 || params->height > 4096)
            params->result = -EINVAL;
        else
        {
            /* DXVK sees Wine's PE dispatchable handles, not host Vulkan
             * handles. Translate them through Wine's own client objects. */
            physical_device = vulkan_physical_device_from_handle(
                (VkPhysicalDevice)(UINT_PTR)params->physical_device);
            device = vulkan_device_from_handle((VkDevice)(UINT_PTR)params->device);
            if (!physical_device || !device ||
                device->physical_device != physical_device)
                params->result = -EXDEV;
            else
            {
                params->result = apcvr_wine_gpu_broker_allocate_target(
                    physical_device->host.physical_device,
                    device->host.device, params->width, params->height,
                    &params->buffer_id, &output_image);
                /* VkImage is not wrapped by this Wine revision, so the
                 * native non-dispatchable handle is also the PE handle. */
                params->output_image = (uint64_t)(uintptr_t)output_image;
            }
        }
    }
    else if (params->operation == APCVR_GPU_BRIDGE_PUBLISH)
    {
        if (!params->buffer_id || !params->frame_id ||
            !params->device || !params->producer_semaphore)
            params->result = -EINVAL;
        else
        {
            device = vulkan_device_from_handle((VkDevice)(UINT_PTR)params->device);
            semaphore = vulkan_semaphore_from_handle(
                (VkSemaphore)(UINT_PTR)params->producer_semaphore);
            if (!device || !semaphore)
                params->result = -EINVAL;
            else
            {
                /* VkSemaphore is wrapped too; export its host-side handle. */
                params->result = apcvr_wine_gpu_broker_publish_semaphore(
                    params->buffer_id, params->frame_id,
                    device->host.device, semaphore->host.semaphore);
            }
        }
    }
    else if (params->operation == APCVR_GPU_BRIDGE_TRY_WAIT)
        params->result = params->buffer_id
            ? apcvr_wine_gpu_broker_try_wait_buffer(params->buffer_id) : -EINVAL;
    else if (params->operation == APCVR_GPU_BRIDGE_WAIT)
        params->result = params->buffer_id
            ? apcvr_wine_gpu_broker_wait_buffer(params->buffer_id) : -EINVAL;
    else if (params->operation == APCVR_GPU_BRIDGE_RELEASE)
        params->result = params->buffer_id
            ? apcvr_wine_gpu_broker_release_target(params->buffer_id) : -EINVAL;
    else
        params->result = -EINVAL;

    return STATUS_SUCCESS;
}

void wine_vkDestroyDevice(VkDevice client_device, const VkAllocationCallbacks *allocator)
""",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    (void *)thunk64_vkWriteMicromapsPropertiesEXT,\n};",
    "    (void *)thunk64_vkWriteMicromapsPropertiesEXT,\n"
    "    apcvr_gpu_broker_call,\n};",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    (void *)thunk32_vkWriteMicromapsPropertiesEXT,\n};",
    "    (void *)thunk32_vkWriteMicromapsPropertiesEXT,\n"
    "    apcvr_gpu_broker_call,\n};",
)
print("Installed the versioned APCVR PE export and Wine ARM64EC PE-to-Unix dispatch.")
