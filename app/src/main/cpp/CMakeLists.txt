cmake_minimum_required(VERSION 3.22.1)
project(apcvr_runtime LANGUAGES CXX)

add_library(apcvr_runtime SHARED
    runtime_bridge.cpp
    android_gpu_buffer_broker.cpp
    gpu_broker_server.cpp
    gpu_broker_client.cpp
    gpu_broker_client_jni.cpp
    android_gpu_buffer_vulkan.cpp
)
target_compile_features(apcvr_runtime PRIVATE cxx_std_17)
target_compile_options(apcvr_runtime PRIVATE -Wall -Wextra -Werror=return-type)
target_link_libraries(apcvr_runtime PRIVATE android log EGL GLESv2 vulkan)
