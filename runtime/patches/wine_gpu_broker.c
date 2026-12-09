#include "config.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "wine/debug.h"
#include "apcvr_wine_gpu_broker.h"

WINE_DEFAULT_DEBUG_CHANNEL(apcvr_gpu);

typedef ApcvrGpuBrokerClient *(*connect_fn)(void);
typedef void (*disconnect_fn)(ApcvrGpuBrokerClient *);

static pthread_mutex_t broker_lock = PTHREAD_MUTEX_INITIALIZER;
static void *broker_library;
static ApcvrGpuBrokerClient *broker_client;
static connect_fn broker_connect;
static disconnect_fn broker_disconnect;
static unsigned int broker_users;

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

    *(void **)(&broker_connect) =
        dlsym(broker_library, "apcvr_gpu_broker_connect_from_environment");
    *(void **)(&broker_disconnect) =
        dlsym(broker_library, "apcvr_gpu_broker_disconnect");
    if (!broker_connect || !broker_disconnect)
    {
        WARN("GPU broker C ABI exports are incomplete\n");
        dlclose(broker_library);
        broker_library = NULL;
        broker_connect = NULL;
        broker_disconnect = NULL;
        pthread_mutex_unlock(&broker_lock);
        return 0;
    }

    broker_client = broker_connect();
    if (!broker_client)
    {
        WARN("GPU broker endpoint is not available\n");
        dlclose(broker_library);
        broker_library = NULL;
        broker_connect = NULL;
        broker_disconnect = NULL;
        pthread_mutex_unlock(&broker_lock);
        return 0;
    }

    broker_users = 1;
    TRACE("Connected Wine Vulkan to the APCVR GPU broker\n");
    pthread_mutex_unlock(&broker_lock);
    return 1;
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
