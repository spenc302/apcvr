#pragma once

#include "apcvr_gpu_broker.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wine Unix-side lifetime wrapper around libapcvr_gpu_broker.so. */
int apcvr_wine_gpu_broker_init(void);
void apcvr_wine_gpu_broker_shutdown(void);
ApcvrGpuBrokerClient* apcvr_wine_gpu_broker_client(void);

#ifdef __cplusplus
}
#endif
