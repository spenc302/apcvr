cmake_minimum_required(VERSION 3.22.1)
project(apcvr_runtime LANGUAGES CXX)

# Standalone C ABI for Wine/FEX Unix-side graphics modules. This must remain a
# separate ELF shared object so the translated Windows runtime can dlopen it.
add_library(apcvr_gpu_broker SHARED
    android_gpu_buffer_broker.cpp
    gpu_broker_server.cpp
    gpu_broker_client.cpp
    gpu_broker_client_jni.cpp
    android_gpu_buffer_vulkan.cpp
)
target_compile_features(apcvr_gpu_broker PRIVATE cxx_std_17)
target_compile_definitions(apcvr_gpu_broker PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
target_compile_options(apcvr_gpu_broker PRIVATE -Wall -Wextra -Werror=return-type)
target_link_libraries(apcvr_gpu_broker PRIVATE android log EGL GLESv2 vulkan)

# JNI launcher and Wine process bridge. It depends on the broker library so the
# same broker implementation is available to the app and Wine child processes.
add_library(apcvr_runtime SHARED
    runtime_bridge.cpp
)
target_compile_features(apcvr_runtime PRIVATE cxx_std_17)
target_compile_options(apcvr_runtime PRIVATE -Wall -Wextra -Werror=return-type)
target_link_libraries(apcvr_runtime PRIVATE apcvr_gpu_broker android log)
