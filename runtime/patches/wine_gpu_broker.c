#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "wine/debug.h"
#include "apcvr_wine_gpu_broker.h"

WINE_DEFAULT_DEBUG_CHANNEL(apcvr_gpu);

typedef ApcvrGpuBrokerClient *(*connect_fn)(void);
typedef void (*disconnect_fn)(ApcvrGpuBrokerClient *);
typedef int (*allocate_fn)(
    ApcvrGpuBrokerClient *, uint32_t, uint32_t, uint64_t *, AHardwareBuffer **);
typedef int (*publish_fn)(ApcvrGpuBrokerClient *, uint64_t, uint64_t, int);
typedef int (*wait_fn)(ApcvrGpuBrokerClient *, uint64_t);
typedef int (*try_wait_fn)(ApcvrGpuBrokerClient *, uint64_t);
typedef int (*release_fn)(ApcvrGpuBrokerClient *, uint64_t);
typedef ApcvrVulkanHardwareBuffer *(*import_vulkan_fn)(
    VkPhysicalDevice, VkDevice, AHardwareBuffer *, VkImageUsageFlags);
typedef VkImage (*vulkan_image_fn)(ApcvrVulkanHardwareBuffer *);
typedef void (*destroy_vulkan_fn)(VkDevice, ApcvrVulkanHardwareBuffer *);
typedef VkResult (*create_sync_semaphore_fn)(VkDevice, VkSemaphore *);
typedef VkResult (*export_sync_fd_fn)(VkDevice, VkSemaphore, int *);
typedef VkResult (*import_sync_fd_fn)(VkDevice, VkSemaphore, int);

static pthread_mutex_t broker_lock = PTHREAD_MUTEX_INITIALIZER;
static void *broker_library;
static ApcvrGpuBrokerClient *broker_client;
static unsigned int broker_users;
static int broker_gpu_extensions_enabled;

struct apcvr_frame_target {
    uint64_t buffer_id;
    VkDevice device;
    ApcvrVulkanHardwareBuffer *imported;
    struct apcvr_frame_target *next;
};
static struct apcvr_frame_target *frame_targets;

static connect_fn broker_connect;
static disconnect_fn broker_disconnect;
static allocate_fn broker_allocate;
static publish_fn broker_publish;
static wait_fn broker_wait;
static try_wait_fn broker_try_wait;
static release_fn broker_release;
static import_vulkan_fn broker_import_vulkan;
static vulkan_image_fn broker_vulkan_image;
static destroy_vulkan_fn broker_destroy_vulkan;
static create_sync_semaphore_fn broker_create_sync_semaphore;
static export_sync_fd_fn broker_export_sync_fd;
static import_sync_fd_fn broker_import_sync_fd;

#define LOAD_BROKER_SYMBOL(target, name) \
    do { \
        void *symbol = dlsym(broker_library, name); \
        if (!symbol || sizeof(symbol) != sizeof(target)) goto missing_symbol; \
        memcpy(&(target), &symbol, sizeof(target)); \
    } while (0)

#define CLEAR_BROKER_SYMBOLS() do { \
    broker_connect = NULL; broker_disconnect = NULL; \
    broker_allocate = NULL; broker_publish = NULL; \
    broker_wait = NULL; broker_try_wait = NULL; broker_release = NULL; \
    broker_import_vulkan = NULL; broker_vulkan_image = NULL; \
    broker_destroy_vulkan = NULL; broker_create_sync_semaphore = NULL; \
    broker_export_sync_fd = NULL; broker_import_sync_fd = NULL; \
} while (0)

int apcvr_wine_gpu_broker_init(void)
{
    const char *socket_path;

    pthread_mutex_lock(&broker_lock);
    if (broker_client)
    {
        ++broker_users;
        pthread_mutex_unlock(&broker_lock);
        return 1;
    }

    socket_path = getenv("APCVR_GPU_BROKER_SOCKET");
    if (!socket_path || !socket_path[0])
    {
        pthread_mutex_unlock(&broker_lock);
        return 0;
    }

    broker_library = dlopen("libapcvr_gpu_broker.so", RTLD_NOW | RTLD_LOCAL);
    if (!broker_library)
    {
        WARN("GPU broker library unavailable: %s\n", dlerror());
        pthread_mutex_unlock(&broker_lock);
        return 0;
    }

    LOAD_BROKER_SYMBOL(broker_connect,
        "apcvr_gpu_broker_connect_from_environment");
    LOAD_BROKER_SYMBOL(broker_disconnect, "apcvr_gpu_broker_disconnect");
    LOAD_BROKER_SYMBOL(broker_allocate, "apcvr_gpu_broker_allocate_rgba8");
    LOAD_BROKER_SYMBOL(broker_publish, "apcvr_gpu_broker_publish_frame");
    LOAD_BROKER_SYMBOL(broker_wait, "apcvr_gpu_broker_wait_buffer");
    LOAD_BROKER_SYMBOL(broker_try_wait, "apcvr_gpu_broker_try_wait_buffer");
    LOAD_BROKER_SYMBOL(broker_release, "apcvr_gpu_broker_release_buffer");
    LOAD_BROKER_SYMBOL(broker_import_vulkan,
        "apcvr_import_hardware_buffer_to_vulkan");
    LOAD_BROKER_SYMBOL(broker_vulkan_image,
        "apcvr_vulkan_hardware_buffer_image");
    LOAD_BROKER_SYMBOL(broker_destroy_vulkan,
        "apcvr_destroy_vulkan_hardware_buffer");
    LOAD_BROKER_SYMBOL(broker_create_sync_semaphore,
        "apcvr_vulkan_create_sync_fd_semaphore");
    LOAD_BROKER_SYMBOL(broker_export_sync_fd,
        "apcvr_vulkan_export_sync_fd");
    LOAD_BROKER_SYMBOL(broker_import_sync_fd,
        "apcvr_vulkan_import_sync_fd");

    broker_client = broker_connect();
    if (!broker_client)
    {
        WARN("GPU broker endpoint is not available\n");
        goto missing_symbol;
    }

    broker_users = 1;
    TRACE("Connected Wine Vulkan to the APCVR GPU broker\n");
    pthread_mutex_unlock(&broker_lock);
    return 1;

missing_symbol:
    WARN("GPU broker library is missing a required C ABI export\n");
    if (broker_library) dlclose(broker_library);
    broker_library = NULL;
    broker_client = NULL;
    broker_users = 0;
    CLEAR_BROKER_SYMBOLS();
    pthread_mutex_unlock(&broker_lock);
    return 0;
}

void apcvr_wine_gpu_broker_shutdown(void)
{
    pthread_mutex_lock(&broker_lock);
    if (broker_users && --broker_users == 0 && frame_targets)
    {
        WARN("Keeping broker loaded because Vulkan frame targets remain allocated; release them before destroying the Vulkan instance.\\n");
        broker_users = 1;
    }
    else if (!broker_users)
    {
        broker_gpu_extensions_enabled = 0;
        if (broker_client && broker_disconnect)
            broker_disconnect(broker_client);
        broker_client = NULL;
        if (broker_library) dlclose(broker_library);
        broker_library = NULL;
        CLEAR_BROKER_SYMBOLS();
    }
    pthread_mutex_unlock(&broker_lock);
}


VkResult apcvr_wine_gpu_broker_create_device(
    PFN_vkCreateDevice next, VkPhysicalDevice physical_device,
    const VkDeviceCreateInfo *create_info,
    const VkAllocationCallbacks *allocator, VkDevice *out_device)
{
    /* The runtime requires Vulkan 1.1. The KHR external-memory,
     * external-semaphore, dedicated-allocation, memory-requirements2 and
     * sampler-YCbCr dependencies are core in 1.1; only these three
     * extension names still need explicit enablement. */
    static const char *const broker_extensions[] = {
        "VK_ANDROID_external_memory_android_hardware_buffer",
        "VK_KHR_external_semaphore_fd",
        "VK_EXT_queue_family_foreign",
    };
    const uint32_t extension_count =
        sizeof(broker_extensions) / sizeof(broker_extensions[0]);
    const char **names;
    VkDeviceCreateInfo augmented;
    uint32_t count, i, j;
    VkResult result;

    if (!next || !create_info || !out_device)
        return VK_ERROR_INITIALIZATION_FAILED;
    pthread_mutex_lock(&broker_lock);
    const int broker_ready = broker_client != NULL;
    pthread_mutex_unlock(&broker_lock);
    if (!broker_ready ||
        (create_info->enabledExtensionCount && !create_info->ppEnabledExtensionNames))
    {
        result = next(physical_device, create_info, allocator, out_device);
        if (result == VK_SUCCESS)
        {
            pthread_mutex_lock(&broker_lock);
            broker_gpu_extensions_enabled = 0;
            pthread_mutex_unlock(&broker_lock);
        }
        return result;
    }

    count = create_info->enabledExtensionCount;
    names = malloc((count + extension_count) * sizeof(*names));
    if (!names)
    {
        result = next(physical_device, create_info, allocator, out_device);
        if (result == VK_SUCCESS)
        {
            pthread_mutex_lock(&broker_lock);
            broker_gpu_extensions_enabled = 0;
            pthread_mutex_unlock(&broker_lock);
        }
        return result;
    }

    for (i = 0; i < count; ++i)
        names[i] = create_info->ppEnabledExtensionNames[i];

    for (i = 0; i < extension_count; ++i)
    {
        for (j = 0; j < count; ++j)
            if (!strcmp(names[j], broker_extensions[i])) break;
        if (j == count)
            names[count++] = broker_extensions[i];
    }

    augmented = *create_info;
    augmented.enabledExtensionCount = count;
    augmented.ppEnabledExtensionNames = names;
    result = next(physical_device, &augmented, allocator, out_device);
    free(names);

    if (result == VK_SUCCESS)
    {
        pthread_mutex_lock(&broker_lock);
        broker_gpu_extensions_enabled = 1;
        pthread_mutex_unlock(&broker_lock);
        TRACE("Enabled Android AHardwareBuffer, foreign ownership and sync-file interop on the host device\n");
        return result;
    }

    *out_device = VK_NULL_HANDLE;
    WARN("Host Vulkan rejected broker interop extensions (%d); retrying without them\n",
         result);
    result = next(physical_device, create_info, allocator, out_device);
    if (result == VK_SUCCESS)
    {
        pthread_mutex_lock(&broker_lock);
        broker_gpu_extensions_enabled = 0;
        pthread_mutex_unlock(&broker_lock);
    }
    return result;
}

int apcvr_wine_gpu_broker_allocate_rgba8(
    uint32_t width, uint32_t height, uint64_t *buffer_id,
    AHardwareBuffer **out_buffer)
{
    int result;
    pthread_mutex_lock(&broker_lock);
    result = broker_client && broker_allocate
        ? broker_allocate(broker_client, width, height, buffer_id, out_buffer)
        : -ENOTCONN;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

int apcvr_wine_gpu_broker_publish_frame(
    uint64_t buffer_id, uint64_t frame_id, int producer_fence_fd)
{
    int result;
    pthread_mutex_lock(&broker_lock);
    result = broker_client && broker_publish
        ? broker_publish(broker_client, buffer_id, frame_id, producer_fence_fd)
        : -ENOTCONN;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

int apcvr_wine_gpu_broker_wait_buffer(uint64_t buffer_id)
{
    int result;
    pthread_mutex_lock(&broker_lock);
    result = broker_client && broker_wait
        ? broker_wait(broker_client, buffer_id) : -ENOTCONN;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

int apcvr_wine_gpu_broker_ready(void)
{
    int ready;
    pthread_mutex_lock(&broker_lock);
    ready = broker_client != NULL;
    pthread_mutex_unlock(&broker_lock);
    return ready;
}

int apcvr_wine_gpu_broker_device_supports_external(VkDevice device)
{
    int supported;
    pthread_mutex_lock(&broker_lock);
    /* The current provider uses one DXVK Vulkan device per Wine process.
     * Track whether the most recently created host device accepted the full
     * broker extension set; never assume FOREIGN ownership is available. */
    supported = device != VK_NULL_HANDLE && broker_gpu_extensions_enabled;
    pthread_mutex_unlock(&broker_lock);
    return supported;
}

int apcvr_wine_gpu_broker_allocate_target(
    VkPhysicalDevice physical_device, VkDevice device,
    uint32_t eye_width, uint32_t height,
    uint64_t *buffer_id, VkImage *out_image)
{
    struct apcvr_frame_target *target;
    AHardwareBuffer *hardware_buffer = NULL;
    uint64_t allocated_id = 0;
    VkImage image = VK_NULL_HANDLE;
    int result;

    if (!physical_device || !device || !eye_width || !height ||
        eye_width > UINT32_MAX / 2 || !buffer_id || !out_image)
        return -EINVAL;
    if (!apcvr_wine_gpu_broker_device_supports_external(device))
        return -ENOTSUP;

    target = calloc(1, sizeof(*target));
    if (!target) return -ENOMEM;

    pthread_mutex_lock(&broker_lock);
    if (!broker_client || !broker_allocate || !broker_import_vulkan ||
        !broker_vulkan_image || !broker_destroy_vulkan || !broker_release)
    {
        result = -ENOTCONN;
        goto done;
    }

    result = broker_allocate(broker_client, eye_width * 2, height,
                             &allocated_id, &hardware_buffer);
    if (result) goto done;

    target->imported = broker_import_vulkan(
        physical_device, device, hardware_buffer,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    AHardwareBuffer_release(hardware_buffer);
    hardware_buffer = NULL;
    if (!target->imported)
    {
        broker_release(broker_client, allocated_id);
        result = -ENOTSUP;
        goto done;
    }

    image = broker_vulkan_image(target->imported);
    if (image == VK_NULL_HANDLE)
    {
        broker_destroy_vulkan(device, target->imported);
        target->imported = NULL;
        broker_release(broker_client, allocated_id);
        result = -EIO;
        goto done;
    }

    target->buffer_id = allocated_id;
    target->device = device;
    target->next = frame_targets;
    frame_targets = target;
    *buffer_id = allocated_id;
    *out_image = image;
    target = NULL;
    result = 0;

done:
    if (hardware_buffer) AHardwareBuffer_release(hardware_buffer);
    pthread_mutex_unlock(&broker_lock);
    free(target);
    return result;
}

int apcvr_wine_gpu_broker_publish_semaphore(
    uint64_t buffer_id, uint64_t frame_id,
    VkDevice device, VkSemaphore semaphore)
{
    struct apcvr_frame_target *target;
    int fence_fd = -1;
    VkResult vk_result;
    int result = -ENOENT;

    if (!buffer_id || !device || !semaphore) return -EINVAL;
    pthread_mutex_lock(&broker_lock);
    for (target = frame_targets; target; target = target->next)
        if (target->buffer_id == buffer_id) break;
    if (!target || target->device != device || !broker_client ||
        !broker_export_sync_fd || !broker_publish)
        goto done;

    vk_result = broker_export_sync_fd(device, semaphore, &fence_fd);
    if (vk_result != VK_SUCCESS)
    {
        result = -EIO;
        goto done;
    }
    result = broker_publish(broker_client, buffer_id, frame_id, fence_fd);
    close(fence_fd);
done:
    pthread_mutex_unlock(&broker_lock);
    return result;
}

int apcvr_wine_gpu_broker_try_wait_buffer(uint64_t buffer_id)
{
    int result;
    pthread_mutex_lock(&broker_lock);
    result = broker_client && broker_try_wait
        ? broker_try_wait(broker_client, buffer_id) : -ENOTCONN;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

void apcvr_wine_gpu_broker_release_device_targets(VkDevice client_device)
{
    struct wine_device *wine_device;
    struct apcvr_frame_target **cursor, *target;
    VkDevice host_device;

    if (!client_device) return;
    wine_device = wine_device_from_handle(client_device);
    if (!wine_device) return;
    host_device = wine_device->obj.host.device;

    pthread_mutex_lock(&broker_lock);
    for (cursor = &frame_targets; *cursor; )
    {
        target = *cursor;
        if (target->device != host_device)
        {
            cursor = &target->next;
            continue;
        }

        *cursor = target->next;
        if (broker_destroy_vulkan && target->imported)
            broker_destroy_vulkan(host_device, target->imported);
        target->imported = NULL;
        /* If the Quest consumer has not released this slot yet, closing the
         * broker client at instance teardown will drop the server-side owner.
         * The EGL renderer retains its own AHardwareBuffer reference. */
        if (broker_client && broker_release)
            (void)broker_release(broker_client, target->buffer_id);
        free(target);
    }
    pthread_mutex_unlock(&broker_lock);
}

int apcvr_wine_gpu_broker_release_target(uint64_t buffer_id)
{
    struct apcvr_frame_target **cursor, *target;
    int result;

    if (!buffer_id) return -EINVAL;
    pthread_mutex_lock(&broker_lock);
    for (cursor = &frame_targets; *cursor; cursor = &(*cursor)->next)
        if ((*cursor)->buffer_id == buffer_id) break;
    target = *cursor;
    if (!target || !broker_client)
    {
        result = -ENOENT;
        goto done;
    }

    if (!broker_wait) { result = -ENOTCONN; goto done; }
    result = broker_wait(broker_client, buffer_id);
    if (result) goto done;

    if (broker_destroy_vulkan && target->imported)
        broker_destroy_vulkan(target->device, target->imported);
    target->imported = NULL;
    result = broker_release(broker_client, buffer_id);
    if (!result)
    {
        *cursor = target->next;
        free(target);
    }
done:
    pthread_mutex_unlock(&broker_lock);
    return result;
}

int apcvr_wine_gpu_broker_release_buffer(uint64_t buffer_id)
{
    int result;
    pthread_mutex_lock(&broker_lock);
    result = broker_client && broker_release
        ? broker_release(broker_client, buffer_id) : -ENOTCONN;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

ApcvrVulkanHardwareBuffer* apcvr_wine_gpu_broker_import_vulkan(
    VkPhysicalDevice physical_device, VkDevice device,
    AHardwareBuffer *hardware_buffer, VkImageUsageFlags usage)
{
    ApcvrVulkanHardwareBuffer *result;
    pthread_mutex_lock(&broker_lock);
    result = broker_import_vulkan
        ? broker_import_vulkan(physical_device, device, hardware_buffer, usage)
        : NULL;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

VkImage apcvr_wine_gpu_broker_vulkan_image(ApcvrVulkanHardwareBuffer *imported)
{
    VkImage result;
    pthread_mutex_lock(&broker_lock);
    result = broker_vulkan_image
        ? broker_vulkan_image(imported) : VK_NULL_HANDLE;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

void apcvr_wine_gpu_broker_destroy_vulkan(
    VkDevice device, ApcvrVulkanHardwareBuffer *imported)
{
    pthread_mutex_lock(&broker_lock);
    if (broker_destroy_vulkan && imported)
        broker_destroy_vulkan(device, imported);
    pthread_mutex_unlock(&broker_lock);
}

VkResult apcvr_wine_gpu_broker_create_sync_fd_semaphore(
    VkDevice device, VkSemaphore *semaphore)
{
    VkResult result;
    pthread_mutex_lock(&broker_lock);
    result = broker_create_sync_semaphore
        ? broker_create_sync_semaphore(device, semaphore)
        : VK_ERROR_EXTENSION_NOT_PRESENT;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

VkResult apcvr_wine_gpu_broker_export_sync_fd(
    VkDevice device, VkSemaphore semaphore, int *out_fd)
{
    VkResult result;
    pthread_mutex_lock(&broker_lock);
    result = broker_export_sync_fd
        ? broker_export_sync_fd(device, semaphore, out_fd)
        : VK_ERROR_EXTENSION_NOT_PRESENT;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

VkResult apcvr_wine_gpu_broker_import_sync_fd(
    VkDevice device, VkSemaphore semaphore, int fd)
{
    VkResult result;
    pthread_mutex_lock(&broker_lock);
    result = broker_import_sync_fd
        ? broker_import_sync_fd(device, semaphore, fd)
        : VK_ERROR_EXTENSION_NOT_PRESENT;
    pthread_mutex_unlock(&broker_lock);
    return result;
}

#undef CLEAR_BROKER_SYMBOLS
#undef LOAD_BROKER_SYMBOL
