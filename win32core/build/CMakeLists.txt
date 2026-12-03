cmake_minimum_required(VERSION 3.22)
project(win32core LANGUAGES C CXX ASM)

set(CMAKE_ANDROID_NDK_API 30)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Shared library: libwin32core.so
add_library(win32core SHARED
    # ntdll - syscall layer
    core/ntdll/ntdll_syscalls.S
    core/ntdll/ntdll_exports.c
    
    # kernel32 - Win32 API personality
    core/kernel32/kernel32_file.c
    core/kernel32/kernel32_memory.c
    core/kernel32/kernel32_thread.c
    core/kernel32/kernel32_sync.c
    core/kernel32/kernel32_loader.c
    
    # loader - PE/COFF
    core/loader/pe_loader.c
    core/loader/graphics_exports.cpp
    
    # handle table
    core/handle/handle_table.c
    
    # TLS
    core/tls/tls.c
    
    # sync primitives
    core/sync/futex.c
    
    # Vulkan ICD
    graphics/vulkan_icd/icd_entry.cpp
    graphics/vulkan_icd/icd_swapchain.cpp
    graphics/vulkan_icd/icd_memory.cpp
    
    # DXGI
    graphics/dxgi/dxgi_factory.cpp
    graphics/dxgi/dxgi_swapchain.cpp
    
    # D3D11
    graphics/d3d11/d3d11_device.cpp
    graphics/d3d11/d3d11_context.cpp
    graphics/d3d11/d3d11_resources.cpp
    
    # Input / Audio
    input/xinput/xinput.cpp
    audio/xaudio2/xaudio2.cpp
    
    # Runtime stubs
    runtime/advapi32/registry.c
    runtime/shell32/shell32.c
    runtime/winhttp/winhttp.c
    
    # Android JNI bridge
    android/jni_bridge.cpp
    android/android_main.cpp
)

target_include_directories(win32core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../core
    ${CMAKE_CURRENT_SOURCE_DIR}/../graphics
    ${CMAKE_CURRENT_SOURCE_DIR}/../input
    ${CMAKE_CURRENT_SOURCE_DIR}/../audio
    ${CMAKE_CURRENT_SOURCE_DIR}/../runtime
    ${CMAKE_CURRENT_SOURCE_DIR}/../android
)

target_link_libraries(win32core PRIVATE
    log
    android
    vulkan
    mediandk
    EGL
    GLESv2
    dl
    pthread
)

target_compile_options(win32core PRIVATE
    -fPIC
    -fvisibility=hidden
    -nostdlib
    -nodefaultlibs
    -DANDROID
    -D__ANDROID_API__=30
    -DDXVK_WSI_ANDROID
    -DVK_USE_PLATFORM_ANDROID_KHR
)

# Find the DXVK Android runtime libraries
set(DXVK_DIR "${CMAKE_SOURCE_DIR}/../../third_party/dxvk/build_dxvk")

# DXVK's Meson build emits the D3D/DXGI entry points as shared libraries.
# Their internal dxvk, WSI, util, SPIR-V and Vulkan support libraries are
# linked into those outputs by Meson.
set(DXVK_LIBS
    ${DXVK_DIR}/src/d3d10/libdxvk_d3d10core.so
    ${DXVK_DIR}/src/d3d11/libdxvk_d3d11.so
    ${DXVK_DIR}/src/dxgi/libdxvk_dxgi.so
)

# Verify they exist
foreach(lib ${DXVK_LIBS})
    if(NOT EXISTS ${lib})
        message(FATAL_ERROR "DXVK lib not found: ${lib}. Build DXVK first.")
    endif()
endforeach()

target_link_libraries(win32core PRIVATE ${DXVK_LIBS})
target_include_directories(win32core PRIVATE
    ${CMAKE_SOURCE_DIR}/../../third_party/dxvk/src
)

# Version script to export only our symbols
target_link_options(win32core PRIVATE
    -Wl,--no-undefined
    -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/win32core.map
)
