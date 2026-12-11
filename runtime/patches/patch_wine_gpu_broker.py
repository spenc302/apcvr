#!/usr/bin/env python3
"""Connect Wine's Unix-side Vulkan module to APCVR's standalone GPU broker."""
from pathlib import Path
import shutil
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: patch_wine_gpu_broker.py WINE_SOURCE_ROOT")

root = Path(sys.argv[1]).resolve()
repo_root = Path(__file__).resolve().parents[2]
module = root / "dlls/winevulkan"

def replace_once(path, old, new):
    file = root / path
    source = file.read_text()
    if new in source:
        return
    if old not in source:
        raise SystemExit(f"Expected Wine source anchor missing in {path}: {old[:120]!r}")
    file.write_text(source.replace(old, new, 1))

module.mkdir(parents=True, exist_ok=True)
shutil.copyfile(
    repo_root / "runtime/include/apcvr_gpu_broker.h",
    module / "apcvr_gpu_broker.h",
)
shutil.copyfile(
    repo_root / "runtime/include/apcvr_gpu_vulkan.h",
    module / "apcvr_gpu_vulkan.h",
)
shutil.copyfile(
    Path(__file__).with_name("wine_gpu_broker.h"),
    module / "apcvr_wine_gpu_broker.h",
)
shutil.copyfile(
    Path(__file__).with_name("wine_gpu_broker.c"),
    module / "apcvr_gpu_broker.c",
)

replace_once(
    "dlls/winevulkan/Makefile.in",
    "UNIX_LIBS = -lwin32u $(PTHREAD_LIBS)",
    "UNIX_LIBS = -lwin32u $(PTHREAD_LIBS) -ldl",
)
replace_once(
    "dlls/winevulkan/Makefile.in",
    "\tvulkan_thunks.c \\\n\twinevulkan.rc",
    "\tvulkan_thunks.c \\\n\tapcvr_gpu_broker.c \\\n\twinevulkan.rc",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    '#include "vulkan_private.h"\n',
    '#include "vulkan_private.h"\n#include "apcvr_wine_gpu_broker.h"\n',
)
replace_once(
    "dlls/winevulkan/vulkan.c",
    '#include "vulkan_private.h"\n',
    '#include "vulkan_private.h"\n#include "apcvr_wine_gpu_broker.h"\n',
)
replace_once(
    "dlls/winevulkan/vulkan.c",
    "    device->obj.p_vkDestroyDevice(device->obj.host.device, NULL /* pAllocator */);\n",
    "    apcvr_wine_gpu_broker_release_device_targets(device->obj.host.device);\n"
    "    device->obj.p_vkDestroyDevice(device->obj.host.device, NULL /* pAllocator */);\n",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    params->result = vk_funcs->p_vkCreateDevice(params->physicalDevice, &pCreateInfo_host, params->pAllocator, params->pDevice);\n",
    "    params->result = apcvr_wine_gpu_broker_create_device(\n"
    "        vk_funcs->p_vkCreateDevice, params->physicalDevice, &pCreateInfo_host,\n"
    "        params->pAllocator, params->pDevice);\n",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    params->result = vk_funcs->p_vkCreateDevice((VkPhysicalDevice)UlongToPtr(params->physicalDevice), &pCreateInfo_host, (const VkAllocationCallbacks *)UlongToPtr(params->pAllocator), &pDevice_host);\n",
    "    params->result = apcvr_wine_gpu_broker_create_device(\n"
    "        vk_funcs->p_vkCreateDevice, (VkPhysicalDevice)UlongToPtr(params->physicalDevice),\n"
    "        &pCreateInfo_host, (const VkAllocationCallbacks *)UlongToPtr(params->pAllocator),\n"
    "        &pDevice_host);\n",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    params->result = wine_vkCreateInstance(&pCreateInfo_host, params->pAllocator, params->pInstance);\n",
    "    params->result = wine_vkCreateInstance(&pCreateInfo_host, params->pAllocator, params->pInstance);\n"
    "    if (params->result == VK_SUCCESS) apcvr_wine_gpu_broker_init();\n",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    params->result = wine_vkCreateInstance(&pCreateInfo_host, (const VkAllocationCallbacks *)UlongToPtr(params->pAllocator), &pInstance_host);\n",
    "    params->result = wine_vkCreateInstance(&pCreateInfo_host, (const VkAllocationCallbacks *)UlongToPtr(params->pAllocator), &pInstance_host);\n"
    "    if (params->result == VK_SUCCESS) apcvr_wine_gpu_broker_init();\n",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    vk_funcs->p_vkDestroyInstance(params->instance, params->pAllocator);\n    return STATUS_SUCCESS;",
    "    vk_funcs->p_vkDestroyInstance(params->instance, params->pAllocator);\n"
    "    apcvr_wine_gpu_broker_shutdown();\n    return STATUS_SUCCESS;",
)
replace_once(
    "dlls/winevulkan/vulkan_thunks.c",
    "    vk_funcs->p_vkDestroyInstance((VkInstance)UlongToPtr(params->instance), (const VkAllocationCallbacks *)UlongToPtr(params->pAllocator));\n    return STATUS_SUCCESS;",
    "    vk_funcs->p_vkDestroyInstance((VkInstance)UlongToPtr(params->instance), (const VkAllocationCallbacks *)UlongToPtr(params->pAllocator));\n"
    "    apcvr_wine_gpu_broker_shutdown();\n    return STATUS_SUCCESS;",
)

print("Patched Wine Vulkan to load and hold the APCVR GPU broker client.")
