#include "config.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "wine/debug.h"
#include "apcvr_wine_gpu_broker.h"

WINE_DEFAULT_DEBUG_CHANNEL(apcvr_gpu);

typedef ApcvrGpuBrokerClient *(*connect_fn)(void);
typedef void (*disconnect_fn)(ApcvrGpuBrokerClient *);
typedef int (*allocate_fn)(
    ApcvrGpuBrokerClient *, uint32_t, uint32_t, uint64_t *, AHardwareBuffer **);
typedef int (*publish_fn)(ApcvrGpuBrokerClient *, uint64_t, uint64_t, int);
typedef int (*wait_fn)(ApcvrGpuBrokerClient *, uint64_t);
typedef int (*release_fn)(ApcvrGpuBrokerClient *, uint64_t);
typedef ApcvrVulkanHardwareBuffer *(*import_vulkan_fn)(
    VkPhysicalDevice, VkDevice, AHardwareBuffer *, VkImageUsageFlags);
typedef VkImage (*vulkan_image_fn)(ApcvrVulkanHardwareBuffer *);
typedef void (*destroy_vulkan_fn)(VkDevice, ApcvrVulkanHardwareBuffer *);

static pthread_mutex_t broker_lock = PTHREAD_MUTEX_INITIALIZER;
static void *broker_library;
static ApcvrGpuBrokerClient *broker_client;
static unsigned int broker_users;

static connect_fn broker_connect;
static disconnect_fn broker_disconnect;
static allocate_fn broker_allocate;
static publish_fn broker_publish;
static wait_fn broker_wait;
static release_fn broker_release;
static import_vulkan_fn broker_import_vulkan;
static vulkan_image_fn broker_vulkan_image;
static destroy_vulkan_fn broker_destroy_vulkan;

#define LOAD_BROKER_SYMBOL(target, name) \
    do { *(void **)(&(target)) = dlsym(broker_library, name); \
         if (!(target)) goto missing_symbol; } while (0)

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
    LOAD_BROKER_SYMBOL(broker_release, "apcvr_gpu_broker_release_buffer");
    LOAD_BROKER_SYMBOL(broker_import_vulkan,
        "apcvr_import_hardware_buffer_to_vulkan");
    LOAD_BROKER_SYMBOL(broker_vulkan_image,
        "apcvr_vulkan_hardware_buffer_image");
    LOAD_BROKER_SYMBOL(broker_destroy_vulkan,
        "apcvr_destroy_vulkan_hardware_buffer");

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
    broker_connect = NULL;
    broker_disconnect = NULL;
    broker_allocate = NULL;
    broker_publish = NULL;
    broker_wait = NULL;
    broker_release = NULL;
    broker_import_vulkan = NULL;
    broker_vulkan_image = NULL;
    broker_destroy_vulkan = NULL;
    pthread_mutex_unlock(&broker_lock);
    return 0;
}

void apcvr_wine_gpu_broker_shutdown(void)
{
    pthread_mutex_lock(&broker_lock);
    if (broker_users && --broker_users == 0)
    {
        if (broker_client && broker_disconnect)
            broker_disconnect(broker_client);
        broker_client = NULL;
        if (broker_library) dlclose(broker_library);
        broker_library = NULL;
        broker_connect = NULL;
        broker_disconnect = NULL;
        broker_allocate = NULL;
        broker_publish = NULL;
        broker_wait = NULL;
        broker_release = NULL;
        broker_import_vulkan = NULL;
        broker_vulkan_image = NULL;
        broker_destroy_vulkan = NULL;
    }
    pthread_mutex_unlock(&broker_lock);
}

ApcvrGpuBrokerClient *apcvr_wine_gpu_broker_client(void)
{
    ApcvrGpuBrokerClient *client;
    pthread_mutex_lock(&broker_lock);
    client = broker_client;
    pthread_mutex_unlock(&broker_lock);
    return client;
}

int apcvr_wine_gpu_broker_allocate_rgba8(
    uint32_t width, uint32_t height, uint64_t *buffer_id,
    AHardwareBuffer **out_buffer)
{
    ApcvrGpuBrokerClient *client = apcvr_wine_gpu_broker_client();
    return client && broker_allocate
        ? broker_allocate(client, width, height, buffer_id, out_buffer)
        : -ENOTCONN;
}

int apcvr_wine_gpu_broker_publish_frame(
    uint64_t buffer_id, uint64_t frame_id, int producer_fence_fd)
{
    ApcvrGpuBrokerClient *client = apcvr_wine_gpu_broker_client();
    return client && broker_publish
        ? broker_publish(client, buffer_id, frame_id, producer_fence_fd)
        : -ENOTCONN;
}

int apcvr_wine_gpu_broker_wait_buffer(uint64_t buffer_id)
{
    ApcvrGpuBrokerClient *client = apcvr_wine_gpu_broker_client();
    return client && broker_wait ? broker_wait(client, buffer_id) : -ENOTCONN;
}

int apcvr_wine_gpu_broker_release_buffer(uint64_t buffer_id)
{
    ApcvrGpuBrokerClient *client = apcvr_wine_gpu_broker_client();
    return client && broker_release
        ? broker_release(client, buffer_id) : -ENOTCONN;
}

ApcvrVulkanHardwareBuffer* apcvr_wine_gpu_broker_import_vulkan(
    VkPhysicalDevice physical_device, VkDevice device,
    AHardwareBuffer *hardware_buffer, VkImageUsageFlags usage)
{
    return broker_import_vulkan
        ? broker_import_vulkan(physical_device, device, hardware_buffer, usage)
        : NULL;
}

VkImage apcvr_wine_gpu_broker_vulkan_image(ApcvrVulkanHardwareBuffer *imported)
{
    return broker_vulkan_image ? broker_vulkan_image(imported) : VK_NULL_HANDLE;
}

void apcvr_wine_gpu_broker_destroy_vulkan(
    VkDevice device, ApcvrVulkanHardwareBuffer *imported)
{
    if (broker_destroy_vulkan && imported)
        broker_destroy_vulkan(device, imported);
}
#undef LOAD_BROKER_SYMBOL
